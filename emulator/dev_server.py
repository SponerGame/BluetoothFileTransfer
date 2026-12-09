"""
Local dev server:
  - HTTP static site (PWA) on http://127.0.0.1:8000/
  - WebSocket ESP32 emulator on ws://127.0.0.1:8765/

Transport framing (sim):
  client → server: [0x00|0x01] + payload   (0=Control, 1=Data)
  server → client: [0x00] + control ACK
"""

from __future__ import annotations

import argparse
import asyncio
import functools
import http.server
import socketserver
import sys
import threading
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
EMU = Path(__file__).resolve().parent
sys.path.insert(0, str(EMU))

from receiver import Receiver  # noqa: E402

CHAN_CTRL = 0x00
CHAN_DATA = 0x01


class QuietHandler(http.server.SimpleHTTPRequestHandler):
    def __init__(self, *args, directory: str | None = None, **kwargs):
        super().__init__(*args, directory=directory, **kwargs)

    def log_message(self, fmt: str, *args) -> None:
        sys.stdout.write("[http] " + (fmt % args) + "\n")


def start_http(port: int, directory: Path) -> socketserver.TCPServer:
    handler = functools.partial(QuietHandler, directory=str(directory))
    httpd = socketserver.ThreadingTCPServer(("127.0.0.1", port), handler)
    httpd.daemon_threads = True
    t = threading.Thread(target=httpd.serve_forever, daemon=True)
    t.start()
    return httpd


async def ws_handler(websocket, out_dir: Path, mtu: int) -> None:
    peer = getattr(websocket, "remote_address", ("?", 0))
    print(f"[ws] connect {peer}")
    pending: list[bytes] = []
    rx = Receiver(out_dir=out_dir, mtu_payload=mtu, notify=pending.append)

    try:
        async for message in websocket:
            if isinstance(message, str):
                message = message.encode()
            if not message:
                continue
            channel, payload = message[0], message[1:]
            pending.clear()
            if channel == CHAN_CTRL:
                rx.on_control(payload)
            elif channel == CHAN_DATA:
                rx.on_data(payload)
            else:
                print(f"[ws] unknown channel {channel}")
                continue
            for pkt in pending:
                await websocket.send(bytes([CHAN_CTRL]) + pkt)
                await asyncio.sleep(0)
    except Exception as exc:  # noqa: BLE001
        print(f"[ws] closed: {exc}")
    finally:
        rx.reset()
        print(f"[ws] disconnect {peer}")


async def run_ws(host: str, port: int, out_dir: Path, mtu: int) -> None:
    from websockets.asyncio.server import serve

    async with serve(lambda ws: ws_handler(ws, out_dir, mtu), host, port):
        print(f"[ws] ESP32 emulator ws://{host}:{port}/")
        await asyncio.Future()


def main() -> int:
    parser = argparse.ArgumentParser(description="BleFiles local HTTP + WS emulator")
    parser.add_argument("--http-port", type=int, default=8000)
    parser.add_argument("--ws-port", type=int, default=8765)
    parser.add_argument("--mtu", type=int, default=180)
    parser.add_argument(
        "--out",
        type=Path,
        default=ROOT / "emulator" / "received",
        help="directory for accepted files",
    )
    args = parser.parse_args()

    args.out.mkdir(parents=True, exist_ok=True)
    httpd = start_http(args.http_port, ROOT)
    print(f"[http] PWA  http://127.0.0.1:{args.http_port}/")
    print(f"[http] open that URL, press «Симулятор», send a file")
    print(f"[recv] files → {args.out}")

    try:
        asyncio.run(run_ws("127.0.0.1", args.ws_port, args.out, args.mtu))
    except KeyboardInterrupt:
        print("\nbye")
    finally:
        httpd.shutdown()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
