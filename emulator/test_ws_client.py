"""E2E client against WebSocket SPP-stream emulator."""

from __future__ import annotations

import argparse
import asyncio
import hashlib
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent
sys.path.insert(0, str(ROOT))

from receiver import (  # noqa: E402
    MSG_BEGIN_ACK,
    MSG_CHUNK_ACK,
    MSG_END_ACK,
    MSG_HELLO_ACK,
    build_begin,
    build_chunk_meta,
    build_end,
    build_hello,
    parse_control,
)
from stream import CHAN_CTRL, CHAN_DATA, StreamParser, encode_frame  # noqa: E402


async def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--url", default="ws://127.0.0.1:8765/")
    parser.add_argument("--name", default="ws-test.bin")
    parser.add_argument("--size", type=int, default=5000)
    args = parser.parse_args()

    from websockets.asyncio.client import connect

    payload = bytes((i * 17) & 0xFF for i in range(args.size))
    file_hash = hashlib.sha256(payload).digest()
    chunk_size = 2048
    mtu = 512
    chunk_count = (len(payload) + chunk_size - 1) // chunk_size

    inbox: asyncio.Queue[dict] = asyncio.Queue()

    def on_frame(channel: int, body: bytes) -> None:
        if channel == CHAN_CTRL:
            inbox.put_nowait(parse_control(body))

    frame_parser = StreamParser(on_frame)

    async def recv_ctrl():
        return await inbox.get()

    async with connect(args.url) as ws:

        async def reader():
            async for message in ws:
                if isinstance(message, str):
                    message = message.encode()
                frame_parser.feed(message)

        task = asyncio.create_task(reader())
        try:
            await ws.send(encode_frame(CHAN_CTRL, build_hello()))
            hello = await recv_ctrl()
            assert hello["type"] == MSG_HELLO_ACK and hello["status"] == 0
            mtu = hello["mtu_payload"]
            print("HELLO_ACK", hello)

            await ws.send(
                encode_frame(
                    CHAN_CTRL,
                    build_begin(
                        file_size=len(payload),
                        chunk_size=chunk_size,
                        chunk_count=chunk_count,
                        file_hash=file_hash,
                        name=args.name,
                    ),
                )
            )
            begin = await recv_ctrl()
            assert begin["type"] == MSG_BEGIN_ACK and begin["status"] == 0
            print("BEGIN_ACK ok")

            for index in range(chunk_count):
                piece = payload[index * chunk_size : (index + 1) * chunk_size]
                ch = hashlib.sha256(piece).digest()
                await ws.send(
                    encode_frame(
                        CHAN_CTRL,
                        build_chunk_meta(index=index, length=len(piece), chunk_hash=ch),
                    )
                )
                off = 0
                while off < len(piece):
                    part = piece[off : off + mtu]
                    await ws.send(encode_frame(CHAN_DATA, part))
                    off += len(part)
                ack = await recv_ctrl()
                assert ack["type"] == MSG_CHUNK_ACK and ack["status"] == 0 and ack["index"] == index
                print(f"CHUNK_ACK {index}")

            await ws.send(encode_frame(CHAN_CTRL, build_end()))
            end = await recv_ctrl()
            assert end["type"] == MSG_END_ACK and end["status"] == 0
            assert end["file_hash"] == file_hash
            print("END_ACK ok", file_hash[:8].hex())
        finally:
            task.cancel()

    print("OK — websocket SPP transfer passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(asyncio.run(main()))
