"""Lit et écrit les entrées de la Zone Control Atlantic (gainable) par la carte io, sans le cloud Somfy.

À lancer avec le Python d'ESPHome (`esphome/.venv/bin/python tools/io_zone.py …`), firmware `io_zone` flashé :
    read 0x01CC 0x01BB            lit des entrées
    dump --out avant.json         lit toutes les entrées connues (~3 min)
    diff avant.json apres.json    ce qui a changé, avec les températures plausibles
    write 0x0123 07D0             montre ce qui serait écrit ; --go écrit, relit, puis remet la valeur
                                  d'origine après --restore-after secondes (--keep pour garder la nouvelle)

La carte n'écrit que les entrées déclarées sous `io_zone: writable:` dans esphome/io-homecontrol.yaml.
"""

from __future__ import annotations

import argparse
import asyncio
import itertools
import json
import re
import time
from collections.abc import Callable, Iterable
from dataclasses import dataclass, field
from pathlib import Path
from typing import TYPE_CHECKING

import io_frames

if TYPE_CHECKING:
    from aioesphomeapi import APIClient, UserService

HUB = "AAAAAA"
ZONE_CONTROL = "4329BE"
LOG = Path(__file__).resolve().parent.parent / "esphome" / "zone.log"

# Marqueur en tête de chaque valeur lue : 0x80 présente, 0x81 absente. Une écriture ne le porte pas.
PRESENT = 0x80
MARKERS = (b"\x80", b"\x81")
HUB_QUIET_S = 1.0
# App Somfy ouverte, la TaHoma interroge le gainable sans arrêt : l'attente doit avoir une fin.
HUB_WAIT_MAX_S = 5.0
ANSWER_TIMEOUT_S = 40.0
ATTEMPTS = 4
BUSY_WAIT_S = 2.0
BUSY_TRIES = 20
TRANSPORT = {io_frames.CMD_OPEN_READ, io_frames.CMD_OPEN_WRITE, io_frames.CMD_BLOCK}

# Tables à une ligne par zone : la zone n est à table + n (d'après les chaudières Atlantic).
ZONES = 5
ZONE_TABLES = (
    0x002E, 0x0045, 0x0062, 0x0073, 0x0088, 0x0099, 0x00BD, 0x00CE, 0x00F0, 0x0109, 0x011A, 0x012B,
    0x0189, 0x01BB, 0x01CC, 0x01E4, 0x01F5,
)  # fmt: skip
# Ce que la TaHoma lit sur la Zone Control, relevé le 2026-12-24.
POLLED = (
    0x0027, 0x002E, 0x0045, 0x0062, 0x0073, 0x0088, 0x0099, 0x00BD, 0x00CE, 0x00F0, 0x0104, 0x013E, 0x013F,
    0x0140, 0x0141, 0x0143, 0x0154, 0x0171, 0x0172, 0x0173, 0x0175, 0x0177, 0x0189, 0x01A6, 0x01BB, 0x01CC,
    0x01DF, 0x01E4, 0x01F5, *range(0x022F, 0x0237), *range(0x0262, 0x026A), *range(0x0295, 0x029D),
    *range(0x02C8, 0x02D0), 0x02DA, 0x02DD,
)  # fmt: skip

OFFSETS = tuple(
    sorted({*POLLED, *(table + zone for table in ZONE_TABLES for zone in range(ZONES + 1))})
)

RESULT = re.compile(
    r"RESULT tag=(?P<tag>\S+) op=\w+ offset=\w+ outcome=(?P<outcome>\w+) status=(?P<status>\w+) length=(?P<length>\d+)"
)
DATA = re.compile(r"DATA tag=(?P<tag>\S+) pos=(?P<pos>\d+) hex=(?P<hex>[0-9A-F.]+)")


class ZoneError(RuntimeError):
    """Une opération sur la Zone Control a échoué."""


@dataclass(frozen=True)
class Answer:
    """Résultat d'une opération, tel que la carte l'a journalisé."""

    outcome: str
    status: int
    value: bytes


@dataclass
class ZoneLog:
    """Suit le journal de la carte : résultats de `io_zone` et trafic de la TaHoma vers la Zone Control."""

    clock: Callable[[], float] = time.monotonic
    hub_seen: float = field(default=float("-inf"))
    _data: dict[str, dict[int, bytes]] = field(default_factory=dict)
    _waiting: dict[str, asyncio.Future[Answer]] = field(default_factory=dict)

    def expect(self, tag: str) -> asyncio.Future[Answer]:
        """Prépare l'attente du résultat étiqueté `tag`."""
        self._waiting[tag] = asyncio.get_running_loop().create_future()
        return self._waiting[tag]

    def forget(self, tag: str) -> None:
        """N'attend plus `tag`."""
        self._waiting.pop(tag, None)
        self._data.pop(tag, None)

    def feed(self, line: str) -> None:
        """Prend une ligne du journal."""
        if match := DATA.search(line):
            chunk = bytes.fromhex(match["hex"].replace(".", ""))
            self._data.setdefault(match["tag"], {})[int(match["pos"])] = chunk
        elif match := RESULT.search(line):
            self._resolve(match)
        elif frame := io_frames.parse_line(line):
            # La carte n'entend pas ses propres émissions : une requête de HUB vient toujours de la TaHoma.
            if frame.src == HUB and frame.dst == ZONE_CONTROL and frame.cmd in TRANSPORT:
                self.hub_seen = self.clock()

    def _resolve(self, match: re.Match[str]) -> None:
        chunks = self._data.pop(match["tag"], {})
        future = self._waiting.pop(match["tag"], None)
        if future is None or future.done():
            return
        value = b"".join(chunks[pos] for pos in sorted(chunks))
        lost = len(value) != int(match["length"])
        future.set_result(
            Answer("log_lost" if lost else match["outcome"], int(match["status"], 16), value)
        )


class ZoneBoard:
    """Lectures et écritures par la carte, qui a son propre identifiant : les réponses faites à la TaHoma
    ne peuvent pas être prises pour les siennes."""

    def __init__(self, client: APIClient, log: ZoneLog, services: dict[str, UserService]) -> None:
        self._client = client
        self._log = log
        self._services = services
        self._tags = itertools.count(int(time.time()) % 100_000 * 1000)

    @classmethod
    async def attach(cls, client: APIClient, log: ZoneLog) -> ZoneBoard:
        """Trouve l'action `zone_read` de la carte, et `zone_write` si le firmware l'a."""
        _, services = await client.list_entities_services()
        found = {service.name: service for service in services}
        if "zone_read" not in found:
            raise ZoneError("firmware sans zone_read : flasher la carte d'abord")
        return cls(client, log, found)

    async def _quiet(self) -> None:
        """Laisse finir une session de la TaHoma, sans l'attendre au-delà de HUB_WAIT_MAX_S."""
        deadline = self._log.clock() + HUB_WAIT_MAX_S
        while self._log.clock() < deadline:
            if (wait := self._log.hub_seen + HUB_QUIET_S - self._log.clock()) <= 0:
                return
            await asyncio.sleep(wait)

    async def _run(self, action: str, arguments: dict[str, str | int]) -> Answer:
        """Lance une action, en attendant que la carte soit libre."""
        for _ in range(BUSY_TRIES):
            answer = await self._send(action, arguments)
            if answer.outcome != "busy":
                break
            await asyncio.sleep(BUSY_WAIT_S)
        return answer

    async def _send(self, action: str, arguments: dict[str, str | int]) -> Answer:
        """Envoie une action et attend son résultat dans le journal."""
        await self._quiet()
        tag = str(next(self._tags))
        future = self._log.expect(tag)
        try:
            await self._client.execute_service(self._services[action], {"tag": tag, **arguments})
            return await asyncio.wait_for(future, ANSWER_TIMEOUT_S)
        except TimeoutError as error:
            raise ZoneError(f"{action} : pas de résultat de la carte") from error
        finally:
            self._log.forget(tag)

    async def read(self, offset: int) -> Answer:
        """Lit une entrée ; recommence si la radio a gêné la lecture."""
        answer = Answer("no_answer", 0xFF, b"")
        lone: bytes | None = None
        for _ in range(ATTEMPTS):
            answer = await self._run("zone_read", {"offset": offset})
            # Un octet seul autre qu'un marqueur est l'accusé d'une écriture ; relu identique, c'est
            # la réponse de l'entrée elle-même (0x95 : elle n'existe pas).
            receipt = len(answer.value) == 1 and answer.value not in MARKERS and answer.value != lone
            lone = answer.value
            if answer.outcome in ("ok", "empty", "refused") and not receipt:
                return answer
        raise ZoneError(f"lecture de {offset:04X} impossible : {answer.outcome}")

    async def read_present(self, offset: int) -> bytes:
        """Lit une entrée qui porte une valeur, sans son marqueur."""
        # Une entrée qui existe répond parfois « 81 FF FF » (sans valeur) : relire suffit.
        for _ in range(ATTEMPTS):
            answer = await self.read(offset)
            if answer.value[:1] == bytes([PRESENT]):
                break
        if len(answer.value) < 2 or answer.value[0] != PRESENT:
            raise ZoneError(f"{offset:04X} ne porte pas de valeur : {answer.value.hex(' ') or 'vide'}")
        return answer.value[1:]

    async def write(self, offset: int, value: bytes) -> None:
        """Écrit une entrée et vérifie sa relecture. Une écriture sans accusé est jugée à la relecture."""
        if "zone_write" not in self._services:
            raise ZoneError("ce firmware ne s'écrit que par ses thermostats, pas par zone_write")
        answer = await self._run("zone_write", {"offset": offset, "value": value.hex()})
        if answer.outcome in ("refused", "busy", "declined", "radio_down"):
            raise ZoneError(f"écriture de {offset:04X} : {answer.outcome} (statut {answer.status:02X})")
        now = await self.read_present(offset)
        if now != value:
            raise ZoneError(
                f"{offset:04X} relu {now.hex(' ')} au lieu de {value.hex(' ')}"
                f" (écriture : {answer.outcome})"
            )


async def write_and_restore(
    board: ZoneBoard, offset: int, value: bytes, restore_after: float | None
) -> bytes:
    """Écrit `value`, puis remet la valeur d'origine après `restore_after` s (None : la garde).

    La valeur d'origine est remise aussi quand l'écriture échoue ou est interrompue.
    """
    original = await board.read_present(offset)
    if len(original) != len(value):
        raise ZoneError(f"{offset:04X} fait {len(original)} octet(s), pas {len(value)}")
    if original == value:
        raise ZoneError(f"{offset:04X} vaut déjà {value.hex(' ')}")
    written = False
    try:
        await board.write(offset, value)
        written = True
        print(f"{offset:04X} : {original.hex(' ')} -> {value.hex(' ')}, vérifié")
        if restore_after is not None:
            await asyncio.sleep(restore_after)
    finally:
        if restore_after is not None or not written:
            await _restore(board, offset, original)
    return original


async def _restore(board: ZoneBoard, offset: int, original: bytes) -> None:
    """Remet `original`, sans écrire si l'entrée la porte déjà."""
    for attempt in range(1, ATTEMPTS + 1):
        try:
            if await board.read_present(offset) != original:
                await board.write(offset, original)
            print(f"{offset:04X} : valeur d'origine {original.hex(' ')} en place, vérifié")
            return
        except ZoneError as error:
            print(f"remise de {offset:04X}, essai {attempt} : {error}")
    raise ZoneError(f"À REMETTRE À LA MAIN : {offset:04X} = {original.hex(' ')}")


async def dump(board: ZoneBoard, offsets: Iterable[int]) -> dict[str, str]:
    """Lit chaque entrée ; une entrée illisible est notée « ? » avec sa raison."""
    values: dict[str, str] = {}
    for offset in offsets:
        try:
            values[f"{offset:04X}"] = (await board.read(offset)).value.hex(" ")
        except ZoneError as error:
            values[f"{offset:04X}"] = f"? {error}"
    return values


def temperatures(value: bytes) -> list[str]:
    """Températures d'intérieur plausibles (5 à 35 °C) lisibles dans `value`, par position et codage."""
    found = []
    for pos in range(len(value) - 1):
        word = int.from_bytes(value[pos : pos + 2])
        found += [f"+{pos}: {word / k:g} °C (×{k})" for k in (100, 10) if 5 <= word / k <= 35]
    return found


def diff(before: dict[str, str], after: dict[str, str]) -> list[str]:
    """Lignes décrivant les entrées qui diffèrent, celles illisibles d'un côté à part."""
    lines = []
    for offset in sorted(before.keys() & after.keys()):
        old, new = before[offset], after[offset]
        if old == new:
            continue
        lines.append(f"{offset}  {old or 'vide'}\n   -> {new or 'vide'}")
        if "?" not in old + new:
            hints = [", ".join(temperatures(bytes.fromhex(v))) for v in (old, new)]
            if any(hints):
                lines.append(f"      {hints[0] or '-'}  ->  {hints[1] or '-'}")
    return lines


def parse_offset(text: str) -> int:
    """Décalage hexadécimal, avec ou sans 0x."""
    offset = int(text, 16)
    if not 0 <= offset <= 0x03FF:
        raise argparse.ArgumentTypeError("décalage attendu entre 0x0000 et 0x03FF")
    return offset


def parse_value(text: str) -> bytes:
    """Valeur hexadécimale de 1 à 4 octets."""
    value = bytes.fromhex(text)
    if not 1 <= len(value) <= 4:
        raise argparse.ArgumentTypeError("valeur attendue de 1 à 4 octets")
    return value


async def _write_command(board: ZoneBoard, args: argparse.Namespace) -> None:
    if not args.go:
        current = await board.read_present(args.offset)
        print(f"{args.offset:04X} vaut {current.hex(' ')} ; --go écrirait {args.value.hex(' ')}")
        return
    await write_and_restore(board, args.offset, args.value, None if args.keep else args.restore_after)


async def run(args: argparse.Namespace) -> None:
    """Exécute une commande qui passe par la carte."""
    from io_capture import recording

    log = ZoneLog()
    async with recording(args.host, args.log, log.feed) as (client, mark):
        mark(f"io_zone {args.command}")
        board = await ZoneBoard.attach(client, log)
        await asyncio.sleep(1)  # laisse le journal montrer une session de la TaHoma en cours
        if args.command == "read":
            for offset, value in (await dump(board, args.offsets)).items():
                print(offset, value or "vide")
        elif args.command == "dump":
            table = await dump(board, OFFSETS)
            args.out.write_text(json.dumps(table, indent=1))
            unread = sum("?" in value for value in table.values())
            print(f"{len(table) - unread} entrées lues, {unread} illisibles, dans {args.out}")
        else:
            await _write_command(board, args)


def build_parser() -> argparse.ArgumentParser:
    """Arguments de la ligne de commande."""
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    parser.add_argument("--host", default="BOARD_IP")
    parser.add_argument("--log", type=Path, default=LOG)
    commands = parser.add_subparsers(dest="command", required=True)
    commands.add_parser("read").add_argument("offsets", type=parse_offset, nargs="+")
    commands.add_parser("dump").add_argument("--out", type=Path, required=True)
    compare = commands.add_parser("diff")
    compare.add_argument("before", type=Path)
    compare.add_argument("after", type=Path)
    write = commands.add_parser("write")
    write.add_argument("offset", type=parse_offset)
    write.add_argument("value", type=parse_value)
    write.add_argument("--go", action="store_true", help="écrit vraiment")
    write.add_argument("--keep", action="store_true", help="garde la nouvelle valeur")
    write.add_argument("--restore-after", type=float, default=60)
    return parser


def main() -> None:
    """Point d'entrée."""
    args = build_parser().parse_args()
    if args.command == "diff":
        lines = diff(json.loads(args.before.read_text()), json.loads(args.after.read_text()))
        print("\n".join(lines) or "aucune différence")
        return
    try:
        asyncio.run(run(args))
    except ZoneError as error:
        raise SystemExit(f"échec : {error}") from error


if __name__ == "__main__":
    main()
