"""Enregistre le journal radio de la carte io-homecontrol (home_io_control) par l'API ESPHome.

Écoute seule : n'émet rien sur le réseau io. À lancer avec le Python d'ESPHome :
    esphome/.venv/bin/python tools/io_capture.py --seconds 60 --out esphome/capture.log
"""

from __future__ import annotations

import argparse
import asyncio
import re
import time
from collections.abc import AsyncIterator, Callable
from contextlib import asynccontextmanager
from pathlib import Path

from aioesphomeapi import APIClient, LogLevel
from aioesphomeapi.api_pb2 import SubscribeLogsResponse

HOST = "BOARD_IP"
PORT = 6053
ANSI = re.compile(r"\x1b\[[0-9;]*m")
SECRETS = Path(__file__).resolve().parent.parent / "esphome" / "secrets.yaml"
SECRET = re.compile(r"\b[0-9A-Fa-f]{32}\b")


def api_key(path: Path = SECRETS) -> str | None:
    """Clé de chiffrement de l'API de la carte ; None si le fichier n'en a pas."""
    match = re.search(r'^api_encryption_key:\s*"?([^"\s]+)', path.read_text(), re.MULTILINE)
    return match[1] if match else None


@asynccontextmanager
async def recording(
    host: str, out: Path, on_line: Callable[[str], None] | None = None
) -> AsyncIterator[tuple[APIClient, Callable[[str], None]]]:
    """Journalise la carte dans `out` ; fournit le client et une fonction de repère.

    `on_line` reçoit chaque ligne de la carte (clé masquée), dans l'ordre.
    """
    client = APIClient(host, PORT, None, noise_psk=api_key())
    await client.connect(login=True)
    try:
        with out.open("a", buffering=1) as log:

            def write(text: str) -> None:
                for line in ANSI.sub("", text).splitlines():
                    log.write(f"{time.time():.3f} {SECRET.sub('<clé>', line)}\n")

            def receive(message: SubscribeLogsResponse) -> None:
                text = message.message.decode(errors="replace")
                write(text)
                if on_line:
                    for line in ANSI.sub("", text).splitlines():
                        on_line(SECRET.sub("<clé>", line))

            unsubscribe = client.subscribe_logs(
                receive,
                log_level=LogLevel.LOG_LEVEL_DEBUG,
            )
            try:
                yield client, lambda label: write(f"### {label}")
            finally:
                unsubscribe()
    finally:
        await client.disconnect()


async def capture(host: str, out: Path, seconds: float) -> None:
    """Enregistre pendant `seconds` secondes."""
    async with recording(host, out):
        await asyncio.sleep(seconds)


def main() -> None:
    """Point d'entrée."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--host", default=HOST)
    parser.add_argument("--seconds", type=float, default=60)
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    asyncio.run(capture(args.host, args.out, args.seconds))


if __name__ == "__main__":
    main()
