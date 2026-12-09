/**
 * BleFiles Protocol v1 — client helpers
 * See PROTOCOL.md
 */

export const UUIDs = Object.freeze({
  service: "bf100000-1a2b-3c4d-5e6f-7a8b9c0d1e2f",
  control: "bf100001-1a2b-3c4d-5e6f-7a8b9c0d1e2f",
  data: "bf100002-1a2b-3c4d-5e6f-7a8b9c0d1e2f",
});

export const Msg = Object.freeze({
  HELLO: 0x01,
  BEGIN: 0x02,
  CHUNK_META: 0x03,
  END: 0x04,
  ABORT: 0x05,
  HELLO_ACK: 0x81,
  BEGIN_ACK: 0x82,
  CHUNK_ACK: 0x83,
  END_ACK: 0x84,
  ERROR: 0x8f,
});

export const PROTOCOL_VERSION = 1;
export const DEFAULT_CHUNK_SIZE = 2048;
export const MAX_NAME_LEN = 64;
export const MAX_CHUNK_RETRIES = 3;
export const ACK_TIMEOUT_MS = 10_000;

/** SPP / UART stream framing */
export const Stream = Object.freeze({
  SYNC0: 0xbf,
  SYNC1: 0x53,
  CHAN_CTRL: 0x00,
  CHAN_DATA: 0x01,
});

export function encodeFrame(channel, payload) {
  const length = payload.length;
  if (length > 0xffff) throw new Error("frame too large");
  const out = new Uint8Array(5 + length + 1);
  out[0] = Stream.SYNC0;
  out[1] = Stream.SYNC1;
  out[2] = channel & 0xff;
  out[3] = length & 0xff;
  out[4] = (length >> 8) & 0xff;
  out.set(payload, 5);
  let xor = out[2] ^ out[3] ^ out[4];
  for (let i = 0; i < length; i++) xor ^= payload[i];
  out[5 + length] = xor & 0xff;
  return out;
}

/** Incremental SPP frame parser */
export class FrameParser {
  constructor(onFrame) {
    this.onFrame = onFrame;
    this.reset();
  }

  reset() {
    this.sync = 0;
    this.hdrGot = 0;
    this.channel = 0;
    this.length = 0;
    this.got = 0;
    this.payload = null;
    this.xor = 0;
  }

  feed(bytes) {
    for (let i = 0; i < bytes.length; i++) this._byte(bytes[i]);
  }

  _byte(b) {
    if (this.sync === 0) {
      if (b === Stream.SYNC0) this.sync = 1;
      return;
    }
    if (this.sync === 1) {
      if (b === Stream.SYNC1) {
        this.sync = 2;
        this.hdrGot = 0;
        this.got = 0;
      } else if (b === Stream.SYNC0) this.sync = 1;
      else this.sync = 0;
      return;
    }
    if (this.hdrGot < 3) {
      if (this.hdrGot === 0) {
        this.channel = b;
        this.xor = b;
      } else if (this.hdrGot === 1) {
        this.length = b;
        this.xor ^= b;
      } else {
        this.length |= b << 8;
        this.xor ^= b;
        this.payload = new Uint8Array(this.length);
        this.got = 0;
      }
      this.hdrGot++;
      return;
    }
    if (this.got < this.length) {
      this.payload[this.got++] = b;
      this.xor ^= b;
      return;
    }
    if (b === (this.xor & 0xff)) this.onFrame(this.channel, this.payload);
    this.sync = 0;
    this.hdrGot = 0;
    this.got = 0;
  }
}

const te = new TextEncoder();
const td = new TextDecoder();

export function hex(bytes) {
  return [...bytes].map((b) => b.toString(16).padStart(2, "0")).join("");
}

export async function sha256(buffer) {
  const digest = await crypto.subtle.digest("SHA-256", buffer);
  return new Uint8Array(digest);
}

export function u16le(n) {
  const b = new Uint8Array(2);
  new DataView(b.buffer).setUint16(0, n, true);
  return b;
}

export function u32le(n) {
  const b = new Uint8Array(4);
  new DataView(b.buffer).setUint32(0, n, true);
  return b;
}

export function concat(...parts) {
  const total = parts.reduce((n, p) => n + p.length, 0);
  const out = new Uint8Array(total);
  let o = 0;
  for (const p of parts) {
    out.set(p, o);
    o += p.length;
  }
  return out;
}

export function buildHello() {
  return new Uint8Array([Msg.HELLO, PROTOCOL_VERSION]);
}

export function buildBegin({ fileSize, chunkSize, chunkCount, fileHash, name }) {
  const nameBytes = te.encode(name);
  if (nameBytes.length < 1 || nameBytes.length > MAX_NAME_LEN) {
    throw new Error(`Имя файла: 1…${MAX_NAME_LEN} байт UTF-8`);
  }
  if (fileHash.length !== 32) throw new Error("fileHash должен быть 32 байта");

  return concat(
    new Uint8Array([Msg.BEGIN]),
    u32le(fileSize >>> 0),
    u16le(chunkSize & 0xffff),
    u32le(chunkCount >>> 0),
    fileHash,
    new Uint8Array([nameBytes.length]),
    nameBytes
  );
}

export function buildChunkMeta({ index, length, chunkHash }) {
  if (chunkHash.length !== 32) throw new Error("chunkHash должен быть 32 байта");
  return concat(
    new Uint8Array([Msg.CHUNK_META]),
    u32le(index >>> 0),
    u16le(length & 0xffff),
    chunkHash
  );
}

export function buildEnd() {
  return new Uint8Array([Msg.END]);
}

export function buildAbort() {
  return new Uint8Array([Msg.ABORT]);
}

export function parseControl(buf) {
  if (!buf || buf.length < 1) throw new Error("Пустое Control-сообщение");
  const view = new DataView(buf.buffer, buf.byteOffset, buf.byteLength);
  const type = buf[0];

  switch (type) {
    case Msg.HELLO_ACK: {
      if (buf.length < 9) throw new Error("HELLO_ACK слишком короткий");
      return {
        type,
        protocolVersion: buf[1],
        mtuPayload: view.getUint16(2, true),
        maxFileSize: view.getUint32(4, true),
        status: buf[8],
      };
    }
    case Msg.BEGIN_ACK: {
      if (buf.length < 2) throw new Error("BEGIN_ACK слишком короткий");
      return { type, status: buf[1] };
    }
    case Msg.CHUNK_ACK: {
      if (buf.length < 6) throw new Error("CHUNK_ACK слишком короткий");
      return {
        type,
        index: view.getUint32(1, true),
        status: buf[5],
      };
    }
    case Msg.END_ACK: {
      if (buf.length < 34) throw new Error("END_ACK слишком короткий");
      return {
        type,
        status: buf[1],
        fileHash: buf.slice(2, 34),
      };
    }
    case Msg.ERROR: {
      if (buf.length < 3) throw new Error("ERROR слишком короткий");
      const msgLen = buf[2];
      const msg = td.decode(buf.slice(3, 3 + msgLen));
      return { type, code: buf[1], message: msg };
    }
    default:
      return { type, raw: buf };
  }
}

export function beginAckLabel(status) {
  return (
    {
      0: "ok",
      1: "файл слишком большой",
      2: "нет места на устройстве",
      3: "недопустимое имя",
      4: "устройство занято",
    }[status] ?? `код ${status}`
  );
}

export function chunkAckLabel(status) {
  return (
    {
      0: "ok",
      1: "хэш чанка не совпал",
      2: "неожиданный индекс",
      3: "ошибка записи",
    }[status] ?? `код ${status}`
  );
}

export function endAckLabel(status) {
  return (
    {
      0: "ok",
      1: "хэш файла не совпал",
      2: "передача неполная / ошибка",
    }[status] ?? `код ${status}`
  );
}

export function sanitizeFileName(name) {
  const base = name.split(/[/\\]/).pop() || "file.bin";
  const cleaned = base.replace(/[^\w.\- ()а-яА-ЯёЁ]+/gi, "_").slice(0, 64);
  return cleaned || "file.bin";
}

export function chunkCountFor(fileSize, chunkSize) {
  if (fileSize === 0) return 0;
  return Math.ceil(fileSize / chunkSize);
}
