"""Décodage hors ligne des trames io-homecontrol journalisées par home_io_control (`io_capture`).

Les lignes `parse_ok` portent la trame décodée (sans CRC). Les lignes `parse_fail` portent le tampon
radio brut : des octets 8N1 (start, 8 bits LSB d'abord, stop) collés bit à bit. Le composant y range
aussi des trames valides dont il ne connaît pas la commande (0x46, 0x48, 0x4A).
"""

from __future__ import annotations

import re
from collections.abc import Iterable, Iterator
from dataclasses import dataclass, field

CMD_OPEN_READ, CMD_OPEN_READ_RESP = 0x46, 0x47
CMD_OPEN_WRITE, CMD_OPEN_WRITE_RESP = 0x48, 0x49
CMD_BLOCK, CMD_BLOCK_RESP = 0x4A, 0x4B
CMD_CHALLENGE, CMD_CHALLENGE_RESP = 0x3C, 0x3D
HEADER_SIZE = 9
MAX_IDLE_BITS = 10
BLOCK_SIZE = 18

LINE = re.compile(
    r"io_capture.*?stage=(?P<stage>parse_ok|parse_fail) freq=(?P<freq>\d+) ts=(?P<ts>\d+)"
    r".*?payload=(?P<payload>(?:[0-9A-F]{2} ?)+)"
)


@dataclass(frozen=True)
class Frame:
    """Une trame io-homecontrol à deux voies, CRC vérifié ou déjà validé par la carte."""

    ts: int
    freq: int
    src: str
    dst: str
    cmd: int
    data: bytes


@dataclass
class Transfer:
    """Une session de transport : ouverture, blocs, fermeture."""

    ts: int
    write: bool
    controller: str
    device: str
    object_class: int
    object_id: int
    offset: int
    length: int
    status: int | None = None
    granted: int | None = None
    blocks: dict[int, bytes] = field(default_factory=dict)

    @property
    def value(self) -> bytes:
        """Octets transférés : les blocs sont numérotés à rebours, le dernier porte le numéro 1."""
        return b"".join(self.blocks[n] for n in sorted(self.blocks, reverse=True))

    @property
    def complete(self) -> bool:
        """Vrai si tous les blocs annoncés ont été vus."""
        expected = self.length if self.write else self.granted
        return expected is not None and len(self.value) == expected


def crc16(data: bytes) -> int:
    """CRC-16/KERMIT (polynôme réfléchi 0x8408, valeur initiale 0)."""
    crc = 0
    for byte in data:
        crc ^= byte
        for _ in range(8):
            crc = (crc >> 1) ^ 0x8408 if crc & 1 else crc >> 1
    return crc


def uart_decode(raw: bytes) -> bytes:
    """Extrait les octets 8N1 d'un tampon brut, en sautant les bits de repos entre deux octets."""
    bits = [(byte >> shift) & 1 for byte in raw for shift in range(7, -1, -1)]
    out = bytearray()
    pos = 0
    while pos + 10 <= len(bits):
        idle = 0
        while out and idle < MAX_IDLE_BITS and pos + 10 < len(bits) and bits[pos]:
            pos += 1
            idle += 1
        if bits[pos] != 0 or bits[pos + 9] != 1:
            break
        out.append(sum(bit << i for i, bit in enumerate(bits[pos + 1 : pos + 9])))
        pos += 10
    return bytes(out)


def split_frame(decoded: bytes) -> bytes | None:
    """Renvoie la trame sans CRC si son CRC est juste, sinon None."""
    if not decoded:
        return None
    size = (decoded[0] & 0x1F) + 1
    if size < HEADER_SIZE or len(decoded) < size + 2:
        return None
    body = decoded[:size]
    return body if crc16(body) == int.from_bytes(decoded[size : size + 2], "little") else None


def parse_line(line: str) -> Frame | None:
    """Décode une ligne de journal ; None si elle ne porte pas de trame valide."""
    match = LINE.search(line)
    if not match:
        return None
    raw = bytes.fromhex(match["payload"])
    body = raw if match["stage"] == "parse_ok" else split_frame(uart_decode(raw))
    if body is None or len(body) < HEADER_SIZE:
        return None
    return Frame(
        ts=int(match["ts"]),
        freq=int(match["freq"]),
        dst=body[2:5].hex().upper(),
        src=body[5:8].hex().upper(),
        cmd=body[8],
        data=body[9:],
    )


def parse_log(lines: Iterable[str]) -> Iterator[Frame]:
    """Toutes les trames valides d'un journal, dans l'ordre."""
    return (frame for line in lines if (frame := parse_line(line)))


def transfers(frames: Iterable[Frame]) -> list[Transfer]:
    """Regroupe les trames de transport en sessions, par couple contrôleur/appareil."""
    done: list[Transfer] = []
    current: dict[tuple[str, str], Transfer] = {}
    for f in frames:
        if f.cmd in (CMD_OPEN_READ, CMD_OPEN_WRITE) and len(f.data) == 9:
            transfer = Transfer(
                ts=f.ts,
                write=f.cmd == CMD_OPEN_WRITE,
                controller=f.src,
                device=f.dst,
                object_class=f.data[1],
                object_id=int.from_bytes(f.data[3:5]),
                offset=int.from_bytes(f.data[5:7]),
                length=int.from_bytes(f.data[7:9]),
            )
            current[(f.src, f.dst)] = transfer
            done.append(transfer)
        elif f.cmd in (CMD_OPEN_READ_RESP, CMD_OPEN_WRITE_RESP) and len(f.data) == 4:
            if transfer := current.get((f.dst, f.src)):
                transfer.status = f.data[1]
                transfer.granted = int.from_bytes(f.data[2:4])
        elif f.cmd in (CMD_BLOCK, CMD_BLOCK_RESP) and len(f.data) > 3:
            write = f.cmd == CMD_BLOCK
            transfer = current.get((f.src, f.dst) if write else (f.dst, f.src))
            if transfer and transfer.write == write:
                transfer.blocks[int.from_bytes(f.data[1:3])] = f.data[3:]
    return done
