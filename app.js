import {
  UUIDs,
  Msg,
  DEFAULT_CHUNK_SIZE,
  MAX_CHUNK_RETRIES,
  ACK_TIMEOUT_MS,
  buildHello,
  buildBegin,
  buildChunkMeta,
  buildEnd,
  buildAbort,
  parseControl,
  sha256,
  hex,
  sanitizeFileName,
  chunkCountFor,
  beginAckLabel,
  chunkAckLabel,
  endAckLabel,
} from "./protocol.js";

const $ = (id) => document.getElementById(id);

const CHAN_CTRL = 0x00;
const CHAN_DATA = 0x01;

const ui = {
  support: $("supportBanner"),
  connectBtn: $("connectBtn"),
  simBtn: $("simBtn"),
  disconnectBtn: $("disconnectBtn"),
  deviceName: $("deviceName"),
  linkStatus: $("linkStatus"),
  mtuValue: $("mtuValue"),
  fileInput: $("fileInput"),
  dropZone: $("dropZone"),
  fileMeta: $("fileMeta"),
  sendBtn: $("sendBtn"),
  abortBtn: $("abortBtn"),
  progressFill: $("progressFill"),
  progressLabel: $("progressLabel"),
  progressDetail: $("progressDetail"),
  log: $("log"),
  clearLog: $("clearLog"),
  installBtn: $("installBtn"),
};

/** @type {"ble" | "sim" | null} */
let mode = null;
/** @type {BluetoothDevice | null} */
let device = null;
/** @type {BluetoothRemoteGATTCharacteristic | null} */
let controlChar = null;
/** @type {BluetoothRemoteGATTCharacteristic | null} */
let dataChar = null;
/** @type {WebSocket | null} */
let simWs = null;

let mtuPayload = 180;
let maxFileSize = 0;
/** @type {File | null} */
let selectedFile = null;
let transferring = false;
let abortRequested = false;

/** @type {((msg: object) => void) | null} */
let pendingResolver = null;
/** @type {number | null} */
let pendingTimer = null;
/** @type {number | null} */
let pendingExpectType = null;

let deferredInstall = null;

function isConnected() {
  if (mode === "ble") return !!device?.gatt?.connected;
  if (mode === "sim") return !!simWs && simWs.readyState === WebSocket.OPEN;
  return false;
}

function simUrl() {
  const q = new URLSearchParams(location.search).get("ws");
  if (q) return q;
  const host = location.hostname || "127.0.0.1";
  return `ws://${host}:8765/`;
}

function log(line, level = "info") {
  const time = new Date().toLocaleTimeString("ru-RU", { hour12: false });
  const el = document.createElement("div");
  el.className = `log-line log-${level}`;
  el.textContent = `[${time}] ${line}`;
  ui.log.prepend(el);
}

function setLink(state, text) {
  ui.linkStatus.dataset.state = state;
  ui.linkStatus.textContent = text;
}

function setProgress(doneBytes, totalBytes, detail = "") {
  const pct =
    totalBytes <= 0 ? 0 : Math.min(100, Math.floor((100 * doneBytes) / totalBytes));
  ui.progressFill.style.width = `${pct}%`;
  ui.progressLabel.textContent = `${pct}%`;
  const mb = (n) => (n / (1024 * 1024)).toFixed(n >= 1024 * 1024 ? 2 : 3);
  ui.progressDetail.textContent =
    detail || (totalBytes ? `${mb(doneBytes)} / ${mb(totalBytes)} МБ` : "—");
}

function clearPendingAck() {
  if (pendingTimer != null) clearTimeout(pendingTimer);
  pendingTimer = null;
  pendingResolver = null;
  pendingExpectType = null;
}

function refreshActions() {
  const bleOk = "bluetooth" in navigator;
  const linked = isConnected();
  ui.connectBtn.disabled = !bleOk || linked || transferring;
  ui.simBtn.disabled = linked || transferring;
  ui.disconnectBtn.disabled = !mode;
  ui.sendBtn.disabled = !(linked && selectedFile && !transferring);
  ui.abortBtn.disabled = !transferring;
  ui.fileInput.disabled = transferring;
}

function checkSupport() {
  const ble = "bluetooth" in navigator;
  const secure = window.isSecureContext;
  if (!ble || !secure) {
    ui.support.hidden = false;
    ui.support.textContent = !secure
      ? "Нужен HTTPS или localhost. Для проверки без BLE: python emulator/dev_server.py → «Симулятор»."
      : "Web Bluetooth нет в этом браузере. На десктопе жмите «Симулятор» (нужен emulator/dev_server.py).";
  }
  refreshActions();
}

function waitAck(expectType, timeoutMs = ACK_TIMEOUT_MS) {
  return new Promise((resolve, reject) => {
    if (pendingResolver) {
      reject(new Error("Уже ждём другой ACK"));
      return;
    }
    pendingExpectType = expectType;
    pendingResolver = (msg) => {
      clearTimeout(pendingTimer);
      pendingTimer = null;
      pendingResolver = null;
      pendingExpectType = null;
      resolve(msg);
    };
    pendingTimer = window.setTimeout(() => {
      pendingResolver = null;
      pendingExpectType = null;
      pendingTimer = null;
      reject(new Error(`Таймаут ожидания ответа 0x${expectType.toString(16)}`));
    }, timeoutMs);
  });
}

function handleControlPayload(buf) {
  let msg;
  try {
    msg = parseControl(buf);
  } catch (err) {
    log(`Битый Control пакет: ${err.message}`, "error");
    return;
  }

  if (msg.type === Msg.ERROR) {
    log(`ERROR code=${msg.code}: ${msg.message || "—"}`, "error");
    if (pendingResolver) {
      const rejectPending = pendingResolver;
      clearTimeout(pendingTimer);
      pendingTimer = null;
      pendingResolver = null;
      pendingExpectType = null;
      rejectPending({
        type: Msg.ERROR,
        error: msg.message || `ERROR ${msg.code}`,
        code: msg.code,
      });
      return;
    }
  }

  if (pendingResolver && pendingExpectType === msg.type) {
    pendingResolver(msg);
    return;
  }

  if (msg.type === Msg.HELLO_ACK) {
    mtuPayload = msg.mtuPayload || 180;
    maxFileSize = msg.maxFileSize || 0;
    ui.mtuValue.textContent = String(mtuPayload);
  }
}

function onControlNotify(event) {
  const value = event.target.value;
  handleControlPayload(new Uint8Array(value.buffer, value.byteOffset, value.byteLength));
}

function clearPendingDisconnect() {
  if (!pendingResolver) return;
  const r = pendingResolver;
  clearPendingAck();
  r({ type: -1, error: "disconnected" });
}

async function writeControl(bytes) {
  if (mode === "sim") {
    if (!simWs || simWs.readyState !== WebSocket.OPEN) throw new Error("симулятор не подключён");
    const frame = new Uint8Array(1 + bytes.length);
    frame[0] = CHAN_CTRL;
    frame.set(bytes, 1);
    simWs.send(frame);
    return;
  }
  await controlChar.writeValueWithResponse(bytes);
}

async function writeDataPieces(bytes) {
  let offset = 0;
  while (offset < bytes.length) {
    if (abortRequested) throw new Error("Отменено");
    const end = Math.min(offset + mtuPayload, bytes.length);
    const slice = bytes.subarray(offset, end);
    if (mode === "sim") {
      const frame = new Uint8Array(1 + slice.length);
      frame[0] = CHAN_DATA;
      frame.set(slice, 1);
      simWs.send(frame);
      // give the event loop a tick so ACKs can arrive between chunks
      await new Promise((r) => setTimeout(r, 0));
    } else if (dataChar.properties.writeWithoutResponse) {
      await dataChar.writeValueWithoutResponse(slice);
    } else {
      await dataChar.writeValueWithResponse(slice);
    }
    offset = end;
  }
}

async function handshake() {
  const helloP = waitAck(Msg.HELLO_ACK);
  await writeControl(buildHello());
  const hello = await helloP;
  if (hello.type === -1) throw new Error("Отключено во время HELLO");
  if (hello.type === Msg.ERROR) throw new Error(hello.error || "ERROR");
  if (hello.status !== 0) throw new Error(`HELLO_ACK status=${hello.status}`);
  if (hello.protocolVersion !== 1) {
    log(`Предупреждение: protocol_version=${hello.protocolVersion}`, "warn");
  }
  mtuPayload = Math.max(20, hello.mtuPayload || 180);
  maxFileSize = hello.maxFileSize || 0;
  ui.mtuValue.textContent = String(mtuPayload);
  log(
    `HELLO_ACK: mtu_payload=${mtuPayload}, max_file=${maxFileSize || "∞"}, ver=${hello.protocolVersion}`
  );
}

async function connectBle() {
  try {
    log("Запрос устройства…");
    try {
      device = await navigator.bluetooth.requestDevice({
        filters: [{ services: [UUIDs.service] }],
        optionalServices: [UUIDs.service],
      });
    } catch (err) {
      if (err.name !== "NotFoundError") throw err;
      log("По service UUID не найдено — выбор из всех устройств", "warn");
      device = await navigator.bluetooth.requestDevice({
        acceptAllDevices: true,
        optionalServices: [UUIDs.service],
      });
    }
  } catch (err) {
    if (err.name === "NotAllowedError") {
      log("Подключение отменено", "warn");
      return;
    }
    log(`requestDevice: ${err.message}`, "error");
    return;
  }

  mode = "ble";
  ui.deviceName.textContent = device.name || "(без имени)";
  device.addEventListener("gattserverdisconnected", onBleDisconnected);

  try {
    setLink("connecting", "подключение…");
    const server = await device.gatt.connect();
    const service = await server.getPrimaryService(UUIDs.service);
    controlChar = await service.getCharacteristic(UUIDs.control);
    dataChar = await service.getCharacteristic(UUIDs.data);
    await controlChar.startNotifications();
    controlChar.addEventListener("characteristicvaluechanged", onControlNotify);
    setLink("connected", "на связи");
    log(`Подключено: ${device.name || device.id}`);
    await handshake();
  } catch (err) {
    log(`Ошибка GATT: ${err.message}`, "error");
    await disconnect();
    return;
  }
  refreshActions();
}

function onBleDisconnected() {
  log("GATT отключён", "warn");
  setLink("idle", "нет связи");
  controlChar = null;
  dataChar = null;
  clearPendingDisconnect();
  if (transferring) abortRequested = true;
  mode = null;
  device = null;
  refreshActions();
}

function connectSim() {
  if (isConnected() || transferring) return;
  const url = simUrl();
  log(`Симулятор: ${url}`);
  setLink("connecting", "подключение…");
  mode = "sim";
  ui.deviceName.textContent = "Python ESP32 emu";

  const ws = new WebSocket(url);
  ws.binaryType = "arraybuffer";
  simWs = ws;

  ws.addEventListener("open", async () => {
    try {
      setLink("connected", "симулятор");
      log("WebSocket симулятор на связи");
      await handshake();
      refreshActions();
    } catch (err) {
      log(`Handshake: ${err.message}`, "error");
      await disconnect();
    }
  });

  ws.addEventListener("message", (ev) => {
    const buf = new Uint8Array(ev.data);
    if (buf.length < 2 || buf[0] !== CHAN_CTRL) return;
    handleControlPayload(buf.subarray(1));
  });

  ws.addEventListener("close", () => {
    if (simWs !== ws) return;
    log("Симулятор отключён", "warn");
    setLink("idle", "нет связи");
    clearPendingDisconnect();
    if (transferring) abortRequested = true;
    simWs = null;
    mode = null;
    ui.deviceName.textContent = "—";
    ui.mtuValue.textContent = "—";
    refreshActions();
  });

  ws.addEventListener("error", () => {
    log("Не удалось открыть WebSocket — запущен ли emulator/dev_server.py?", "error");
  });

  refreshActions();
}

async function disconnect() {
  try {
    if (transferring) {
      abortRequested = true;
      try {
        if (isConnected()) await writeControl(buildAbort());
      } catch (_) {
        /* ignore */
      }
    }
    if (mode === "ble" && device?.gatt?.connected) device.gatt.disconnect();
    if (mode === "sim" && simWs) {
      const ws = simWs;
      simWs = null;
      ws.close();
    }
  } finally {
    mode = null;
    device = null;
    controlChar = null;
    dataChar = null;
    simWs = null;
    ui.deviceName.textContent = "—";
    ui.mtuValue.textContent = "—";
    setLink("idle", "нет связи");
    refreshActions();
  }
}

function showFile(file) {
  selectedFile = file;
  const sizeKb = file.size < 1024 ? `${file.size} B` : `${(file.size / 1024).toFixed(1)} KB`;
  ui.fileMeta.hidden = false;
  ui.fileMeta.innerHTML = `<strong>${sanitizeFileName(file.name)}</strong><span>${sizeKb} · ${file.type || "binary"}</span>`;
  ui.dropZone.classList.add("has-file");
  if (!transferring) setProgress(0, file.size, "готов к отправке");
  refreshActions();
}

async function sendFile() {
  if (!selectedFile || !isConnected() || transferring) return;

  if (maxFileSize > 0 && selectedFile.size > maxFileSize) {
    log(`Файл больше лимита устройства (${maxFileSize} байт)`, "error");
    return;
  }

  transferring = true;
  abortRequested = false;
  refreshActions();
  setProgress(0, selectedFile.size, "хэш файла…");

  const chunkSize = DEFAULT_CHUNK_SIZE;
  const name = sanitizeFileName(selectedFile.name);
  const buffer = await selectedFile.arrayBuffer();
  const fileBytes = new Uint8Array(buffer);
  const fileHash = await sha256(fileBytes);
  const chunks = chunkCountFor(fileBytes.length, chunkSize);

  log(`Файл ${name}, ${fileBytes.length} байт, чанков ${chunks}, sha256=${hex(fileHash).slice(0, 16)}…`);

  try {
    const beginP = waitAck(Msg.BEGIN_ACK);
    await writeControl(
      buildBegin({
        fileSize: fileBytes.length,
        chunkSize,
        chunkCount: chunks,
        fileHash,
        name,
      })
    );
    const beginAck = await beginP;
    if (beginAck.type === -1) throw new Error("Отключено во время BEGIN");
    if (beginAck.type === Msg.ERROR) throw new Error(beginAck.error || "ERROR");
    if (beginAck.status !== 0) {
      throw new Error(`BEGIN отклонён: ${beginAckLabel(beginAck.status)}`);
    }
    log("BEGIN_ACK ok");

    let confirmed = 0;

    for (let index = 0; index < chunks; index++) {
      if (abortRequested) throw new Error("Отменено");

      const start = index * chunkSize;
      const end = Math.min(start + chunkSize, fileBytes.length);
      const piece = fileBytes.subarray(start, end);
      const chunkHash = await sha256(piece);

      let ok = false;
      for (let attempt = 1; attempt <= MAX_CHUNK_RETRIES; attempt++) {
        if (abortRequested) throw new Error("Отменено");

        const ackP = waitAck(Msg.CHUNK_ACK);
        await writeControl(buildChunkMeta({ index, length: piece.length, chunkHash }));
        await writeDataPieces(piece);
        const ack = await ackP;
        if (ack.type === -1) throw new Error("Отключено во время чанка");
        if (ack.type === Msg.ERROR) throw new Error(ack.error || "ERROR");
        if (ack.index !== index) {
          throw new Error(`CHUNK_ACK index=${ack.index}, ждали ${index}`);
        }
        if (ack.status === 0) {
          ok = true;
          break;
        }
        if (ack.status === 1) {
          log(`Чанк ${index}: hash mismatch, retry ${attempt}/${MAX_CHUNK_RETRIES}`, "warn");
          continue;
        }
        throw new Error(`CHUNK_ACK: ${chunkAckLabel(ack.status)}`);
      }

      if (!ok) throw new Error(`Чанк ${index}: исчерпаны повторы`);

      confirmed = end;
      setProgress(confirmed, fileBytes.length, `чанк ${index + 1}/${chunks}`);
    }

    const endP = waitAck(Msg.END_ACK);
    await writeControl(buildEnd());
    const endAck = await endP;
    if (endAck.type === -1) throw new Error("Отключено во время END");
    if (endAck.type === Msg.ERROR) throw new Error(endAck.error || "ERROR");
    if (endAck.status !== 0) {
      throw new Error(
        `END_ACK: ${endAckLabel(endAck.status)} (device=${hex(endAck.fileHash).slice(0, 16)}…)`
      );
    }

    const match = hex(endAck.fileHash) === hex(fileHash);
    setProgress(fileBytes.length, fileBytes.length, "готово");
    log(
      match
        ? `Передача завершена, хэш файла совпал (${hex(fileHash).slice(0, 16)}…)`
        : `END_ACK ok, но хэш в ответе отличается — проверьте прошивку`,
      match ? "ok" : "warn"
    );
  } catch (err) {
    log(`Сбой передачи: ${err.message}`, "error");
    setProgress(0, selectedFile.size, "ошибка");
    try {
      if (isConnected()) await writeControl(buildAbort());
    } catch (_) {
      /* ignore */
    }
  } finally {
    transferring = false;
    abortRequested = false;
    clearPendingAck();
    refreshActions();
  }
}

async function abortTransfer() {
  abortRequested = true;
  log("Отмена…", "warn");
  try {
    if (isConnected()) await writeControl(buildAbort());
  } catch (_) {
    /* ignore */
  }
}

ui.connectBtn.addEventListener("click", () => connectBle().catch((e) => log(e.message, "error")));
ui.simBtn.addEventListener("click", () => connectSim());
ui.disconnectBtn.addEventListener("click", () => disconnect());
ui.sendBtn.addEventListener("click", () => sendFile());
ui.abortBtn.addEventListener("click", () => abortTransfer());
ui.clearLog.addEventListener("click", () => {
  ui.log.innerHTML = "";
});

ui.fileInput.addEventListener("change", () => {
  const f = ui.fileInput.files?.[0];
  // Сбрасываем value, иначе повторный выбор (в т.ч. другого файла) на Android
  // иногда не шлёт change / ломает следующий диалог.
  if (f) showFile(f);
  ui.fileInput.value = "";
});

["dragenter", "dragover"].forEach((ev) => {
  ui.dropZone.addEventListener(ev, (e) => {
    e.preventDefault();
    ui.dropZone.classList.add("drag");
  });
});
["dragleave", "drop"].forEach((ev) => {
  ui.dropZone.addEventListener(ev, (e) => {
    e.preventDefault();
    ui.dropZone.classList.remove("drag");
  });
});
ui.dropZone.addEventListener("drop", (e) => {
  const f = e.dataTransfer?.files?.[0];
  if (f) showFile(f);
});

window.addEventListener("beforeinstallprompt", (e) => {
  e.preventDefault();
  deferredInstall = e;
  ui.installBtn.hidden = false;
});
ui.installBtn.addEventListener("click", async () => {
  if (!deferredInstall) return;
  deferredInstall.prompt();
  await deferredInstall.userChoice;
  deferredInstall = null;
  ui.installBtn.hidden = true;
});

if ("serviceWorker" in navigator) {
  window.addEventListener("load", () => {
    navigator.serviceWorker.register("./sw.js").catch((err) => {
      console.warn("SW register failed", err);
    });
  });
}

checkSupport();
setProgress(0, 0);
setLink("idle", "нет связи");
refreshActions();
