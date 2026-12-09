"""BleFiles SPP stream framing (sync + channel + length + payload + xor)."""

from __future__ import annotations

import struct
from typing import Callable

SYNC0 = 0xBF
SYNC1 = 0x53
CHAN_CTRL = 0x00
CHAN_DATA = 0x01


def encode_frame(channel: int, payload: bytes) -> bytes:
    length = len(payload)
    if length > 0xFFFF:
        raise ValueError("payload too large")
    hdr = bytes([SYNC0, SYNC1, channel & 0xFF]) + struct.pack("<H", length)
    xorv = channel & 0xFF
    xorv ^= length & 0xFF
    xorv ^= (length >> 8) & 0xFF
    for b in payload:
        xorv ^= b
    return hdr + payload + bytes([xorv & 0xFF])


class StreamParser:
    def __init__(self, on_frame: Callable[[int, bytes], None]):
        self._on_frame = on_frame
        self.reset()

    def reset(self) -> None:
        self._sync = 0
        self._hdr_got = 0
        self._channel = 0
        self._length = 0
        self._got = 0
        self._payload = bytearray()
        self._xor = 0

    def feed(self, data: bytes) -> None:
        for b in data:
            self._byte(b)

    def _byte(self, b: int) -> None:
        if self._sync == 0:
            if b == SYNC0:
                self._sync = 1
            return
        if self._sync == 1:
            if b == SYNC1:
                self._sync = 2
                self._hdr_got = 0
                self._got = 0
                self._payload = bytearray()
            elif b == SYNC0:
                self._sync = 1
            else:
                self._sync = 0
            return

        if self._hdr_got < 3:
            if self._hdr_got == 0:
                self._channel = b
                self._xor = b
            elif self._hdr_got == 1:
                self._length = b
                self._xor ^= b
            else:
                self._length |= b << 8
                self._xor ^= b
            self._hdr_got += 1
            return

        if self._got < self._length:
            self._payload.append(b)
            self._xor ^= b
            self._got += 1
            return

        if b == (self._xor & 0xFF):
            self._on_frame(self._channel, bytes(self._payload))
        self._sync = 0
        self._hdr_got = 0
        self._got = 0
