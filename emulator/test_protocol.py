"""In-process client → Receiver transfer test (no BLE / no browser)."""

from __future__ import annotations

import hashlib
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

from receiver import (  # noqa: E402
    MSG_BEGIN_ACK,
    MSG_CHUNK_ACK,
    MSG_END_ACK,
    MSG_HELLO_ACK,
    Receiver,
    build_abort,
    build_begin,
    build_chunk_meta,
    build_end,
    build_hello,
    parse_control,
)


class PipeClient:
    def __init__(self, rx: Receiver) -> None:
        self.rx = rx
        self.inbox: list[bytes] = []
        rx.notify = self.inbox.append

    def write_control(self, data: bytes, *, expect_ack: bool = True) -> dict | None:
        self.inbox.clear()
        self.rx.on_control(data)
        if not self.inbox:
            if expect_ack:
                raise RuntimeError("no ACK")
            return None
        return parse_control(self.inbox[-1])

    def write_data_pieces(self, data: bytes, mtu: int) -> dict | None:
        self.inbox.clear()
        off = 0
        while off < len(data):
            piece = data[off : off + mtu]
            self.rx.on_data(piece)
            off += len(piece)
        if self.inbox:
            return parse_control(self.inbox[-1])
        return None


def transfer(
    payload: bytes,
    name: str,
    *,
    chunk_size: int = 2048,
    mtu: int = 180,
    corrupt_first: bool = False,
    out_dir: Path,
) -> Path:
    rx = Receiver(out_dir=out_dir, mtu_payload=mtu, corrupt_first_chunk_once=corrupt_first)
    client = PipeClient(rx)

    hello = client.write_control(build_hello())
    assert hello["type"] == MSG_HELLO_ACK and hello["status"] == 0
    assert hello["mtu_payload"] == mtu

    file_hash = hashlib.sha256(payload).digest()
    chunk_count = 0 if not payload else (len(payload) + chunk_size - 1) // chunk_size
    begin = client.write_control(
        build_begin(
            file_size=len(payload),
            chunk_size=chunk_size,
            chunk_count=chunk_count,
            file_hash=file_hash,
            name=name,
        )
    )
    assert begin["type"] == MSG_BEGIN_ACK and begin["status"] == 0

    for index in range(chunk_count):
        start = index * chunk_size
        piece = payload[start : start + chunk_size]
        chunk_hash = hashlib.sha256(piece).digest()
        ok = False
        for attempt in range(3):
            client.write_control(
                build_chunk_meta(index=index, length=len(piece), chunk_hash=chunk_hash),
                expect_ack=False,
            )
            ack = client.write_data_pieces(piece, mtu)
            assert ack and ack["type"] == MSG_CHUNK_ACK and ack["index"] == index
            if ack["status"] == 0:
                ok = True
                break
            if ack["status"] == 1:
                print(f"  retry chunk {index} attempt {attempt + 1}")
                continue
            raise AssertionError(f"chunk ack status={ack['status']}")
        assert ok, f"chunk {index} failed"

    end = client.write_control(build_end())
    assert end["type"] == MSG_END_ACK and end["status"] == 0
    assert end["file_hash"] == file_hash

    path = out_dir / name
    assert path.read_bytes() == payload
    return path


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="blefiles-") as tmp:
        out = Path(tmp)
        print("test empty file…")
        transfer(b"", "empty.bin", out_dir=out)

        print("test small file…")
        transfer(b"hello blefiles\n", "hello.txt", chunk_size=8, mtu=5, out_dir=out)

        print("test multi-chunk + forced hash retry…")
        blob = bytes(range(256)) * 20  # 5120 bytes
        transfer(blob, "blob.bin", chunk_size=1024, mtu=100, corrupt_first=True, out_dir=out)

        print("test abort mid-transfer…")
        rx = Receiver(out_dir=out)
        client = PipeClient(rx)
        client.write_control(build_hello())
        payload = b"x" * 3000
        h = hashlib.sha256(payload).digest()
        client.write_control(
            build_begin(
                file_size=len(payload),
                chunk_size=1024,
                chunk_count=3,
                file_hash=h,
                name="abort.bin",
            )
        )
        piece = payload[:1024]
        client.write_control(
            build_chunk_meta(index=0, length=len(piece), chunk_hash=hashlib.sha256(piece).digest()),
            expect_ack=False,
        )
        client.write_data_pieces(piece, 180)
        client.write_control(build_abort(), expect_ack=False)
        assert rx.state.name == "IDLE"
        assert not (out / "abort.bin").exists()

    print("OK — all protocol tests passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
