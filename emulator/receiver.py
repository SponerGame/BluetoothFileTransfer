"""BleFiles Protocol v1 — MCU-side receiver state machine (SPP Control/Data)."""

from __future__ import annotations

import hashlib
import struct
from dataclasses import dataclass, field
from enum import Enum, auto
from pathlib import Path
from typing import Callable

PROTOCOL_VERSION = 1
MTU_PAYLOAD_DEFAULT = 180
MAX_FILE_SIZE = 2 * 1024 * 1024
MAX_NAME_LEN = 64

MSG_HELLO = 0x01
MSG_BEGIN = 0x02
MSG_CHUNK_META = 0x03
MSG_END = 0x04
MSG_ABORT = 0x05
MSG_HELLO_ACK = 0x81
MSG_BEGIN_ACK = 0x82
MSG_CHUNK_ACK = 0x83
MSG_END_ACK = 0x84
MSG_ERROR = 0x8F


class State(Enum):
    IDLE = auto()
    TRANSFER = auto()
    CHUNK = auto()


NotifyFn = Callable[[bytes], None]


@dataclass
class Receiver:
    """Emulates STM32 SPP Control/Data handling."""

    out_dir: Path
    mtu_payload: int = MTU_PAYLOAD_DEFAULT
    max_file_size: int = MAX_FILE_SIZE
    notify: NotifyFn | None = None
    # Force first CHUNK_ACK for index 0 to be hash-mismatch once (tests retries).
    corrupt_first_chunk_once: bool = False

    state: State = State.IDLE
    file_size: int = 0
    chunk_size: int = 0
    chunk_count: int = 0
    expected_index: int = 0
    expect_file_hash: bytes = b""
    file_name: str = ""
    file_hasher: hashlib._Hash | None = None
    received: bytearray = field(default_factory=bytearray)

    chunk_len: int = 0
    bytes_in_chunk: int = 0
    expect_chunk_hash: bytes = b""
    current_index: int = 0
    chunk_buf: bytearray = field(default_factory=bytearray)
    chunk_hasher: hashlib._Hash | None = None
    _corrupt_armed: bool = False

    def __post_init__(self) -> None:
        self.out_dir = Path(self.out_dir)
        self.out_dir.mkdir(parents=True, exist_ok=True)
        self._corrupt_armed = self.corrupt_first_chunk_once

    def _emit(self, payload: bytes) -> None:
        if self.notify:
            self.notify(payload)

    def reset(self) -> None:
        self.state = State.IDLE
        self.file_size = 0
        self.chunk_size = 0
        self.chunk_count = 0
        self.expected_index = 0
        self.expect_file_hash = b""
        self.file_name = ""
        self.file_hasher = None
        self.received = bytearray()
        self.chunk_len = 0
        self.bytes_in_chunk = 0
        self.expect_chunk_hash = b""
        self.current_index = 0
        self.chunk_buf = bytearray()
        self.chunk_hasher = None

    def on_control(self, data: bytes) -> None:
        if not data:
            return
        msg_type = data[0]

        if msg_type == MSG_HELLO:
            self._emit(
                struct.pack(
                    "<BBHIB",
                    MSG_HELLO_ACK,
                    PROTOCOL_VERSION,
                    self.mtu_payload & 0xFFFF,
                    self.max_file_size & 0xFFFFFFFF,
                    0,
                )
            )
            return

        if msg_type == MSG_ABORT:
            self.reset()
            return

        if msg_type == MSG_BEGIN and self.state == State.IDLE:
            self._handle_begin(data)
            return

        if msg_type == MSG_CHUNK_META and self.state == State.TRANSFER:
            self._handle_chunk_meta(data)
            return

        if msg_type == MSG_END and self.state == State.TRANSFER:
            self._handle_end()
            return

        msg = f"bad state={self.state.name} type=0x{msg_type:02x}".encode()
        self._emit(bytes([MSG_ERROR, 1, len(msg)]) + msg)

    def on_data(self, data: bytes) -> None:
        if self.state != State.CHUNK or not data:
            return

        if self.bytes_in_chunk + len(data) > self.chunk_len:
            self._emit(struct.pack("<BIB", MSG_CHUNK_ACK, self.current_index, 3))
            self.reset()
            return

        assert self.chunk_hasher is not None
        self.chunk_hasher.update(data)
        self.chunk_buf.extend(data)
        self.bytes_in_chunk += len(data)

        if self.bytes_in_chunk < self.chunk_len:
            return

        digest = self.chunk_hasher.digest()
        self.chunk_hasher = None

        if self._corrupt_armed and self.current_index == 0:
            self._corrupt_armed = False
            self.chunk_buf = bytearray()
            self.bytes_in_chunk = 0
            self.state = State.TRANSFER
            self._emit(struct.pack("<BIB", MSG_CHUNK_ACK, self.current_index, 1))
            return

        if digest != self.expect_chunk_hash:
            self.chunk_buf = bytearray()
            self.bytes_in_chunk = 0
            self.state = State.TRANSFER
            self._emit(struct.pack("<BIB", MSG_CHUNK_ACK, self.current_index, 1))
            return

        assert self.file_hasher is not None
        self.file_hasher.update(self.chunk_buf)
        self.received.extend(self.chunk_buf)
        self.chunk_buf = bytearray()
        self.bytes_in_chunk = 0
        self.expected_index += 1
        self.state = State.TRANSFER
        self._emit(struct.pack("<BIB", MSG_CHUNK_ACK, self.current_index, 0))

    def _handle_begin(self, data: bytes) -> None:
        if len(data) < 44:
            self._emit(bytes([MSG_BEGIN_ACK, 3]))
            return
        file_size, chunk_size, chunk_count = struct.unpack_from("<IHI", data, 1)
        expect_hash = data[11:43]
        name_len = data[43]
        if name_len < 1 or name_len > MAX_NAME_LEN or len(data) < 44 + name_len:
            self._emit(bytes([MSG_BEGIN_ACK, 3]))
            return
        if file_size > self.max_file_size:
            self._emit(bytes([MSG_BEGIN_ACK, 1]))
            return
        name = data[44 : 44 + name_len].decode("utf-8", errors="replace")
        if "/" in name or "\\" in name:
            self._emit(bytes([MSG_BEGIN_ACK, 3]))
            return

        self.file_size = file_size
        self.chunk_size = chunk_size
        self.chunk_count = chunk_count
        self.expect_file_hash = bytes(expect_hash)
        self.file_name = name
        self.expected_index = 0
        self.received = bytearray()
        self.file_hasher = hashlib.sha256()
        self.state = State.TRANSFER
        self._emit(bytes([MSG_BEGIN_ACK, 0]))

    def _handle_chunk_meta(self, data: bytes) -> None:
        if len(data) < 39:
            msg = b"short CHUNK_META"
            self._emit(bytes([MSG_ERROR, 2, len(msg)]) + msg)
            return
        index, length = struct.unpack_from("<IH", data, 1)
        expect_hash = bytes(data[7:39])
        if index != self.expected_index:
            self._emit(struct.pack("<BIB", MSG_CHUNK_ACK, index, 2))
            return
        self.current_index = index
        self.chunk_len = length
        self.bytes_in_chunk = 0
        self.expect_chunk_hash = expect_hash
        self.chunk_buf = bytearray()
        self.chunk_hasher = hashlib.sha256()
        self.state = State.CHUNK

    def _handle_end(self) -> None:
        assert self.file_hasher is not None
        digest = self.file_hasher.digest()
        status = 0
        if self.expected_index != self.chunk_count:
            status = 2
        elif digest != self.expect_file_hash:
            status = 1

        if status == 0:
            path = self.out_dir / self.file_name
            path.write_bytes(self.received)
        self._emit(bytes([MSG_END_ACK, status]) + digest)
        self.reset()


def build_hello() -> bytes:
    return bytes([MSG_HELLO, PROTOCOL_VERSION])


def build_begin(
    *,
    file_size: int,
    chunk_size: int,
    chunk_count: int,
    file_hash: bytes,
    name: str,
) -> bytes:
    name_b = name.encode("utf-8")
    return (
        bytes([MSG_BEGIN])
        + struct.pack("<IHI", file_size, chunk_size, chunk_count)
        + file_hash
        + bytes([len(name_b)])
        + name_b
    )


def build_chunk_meta(*, index: int, length: int, chunk_hash: bytes) -> bytes:
    return bytes([MSG_CHUNK_META]) + struct.pack("<IH", index, length) + chunk_hash


def build_end() -> bytes:
    return bytes([MSG_END])


def build_abort() -> bytes:
    return bytes([MSG_ABORT])


def parse_control(data: bytes) -> dict:
    if not data:
        raise ValueError("empty")
    t = data[0]
    if t == MSG_HELLO_ACK:
        ver, mtu, maxf, status = struct.unpack_from("<BHIB", data, 1)
        return {
            "type": t,
            "protocol_version": ver,
            "mtu_payload": mtu,
            "max_file_size": maxf,
            "status": status,
        }
    if t == MSG_BEGIN_ACK:
        return {"type": t, "status": data[1]}
    if t == MSG_CHUNK_ACK:
        index, status = struct.unpack_from("<IB", data, 1)
        return {"type": t, "index": index, "status": status}
    if t == MSG_END_ACK:
        return {"type": t, "status": data[1], "file_hash": data[2:34]}
    if t == MSG_ERROR:
        code = data[1]
        n = data[2]
        return {"type": t, "code": code, "message": data[3 : 3 + n].decode()}
    return {"type": t, "raw": data}
