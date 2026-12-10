import {
  Msg,
  Stream,
  DEFAULT_CHUNK_SIZE,
  MAX_CHUNK_RETRIES,
  ACK_TIMEOUT_MS,
  buildHello,
  buildBegin,
  buildChunkMeta,
  buildEnd,
  buildAbort,
  parseControl,
  encodeFrame,
  FrameParser,
  sha256,
  hex,
  sanitizeFileName,
  chunkCountFor,
  beginAckLabel,
  chunkAckLabel,
  endAckLabel,
} from "./protocol.js?v=13";

const $ = (id) => document.getElementById(id);

/** Classic SPP UUID (0x1101) — filter only on desktop; Android SDP often fails with it */
const SPP_SERVICE_CLASS = 0x1101;

function isAndroidUa() {
  return /Android/i.test(navigator.userAgent || "");
}

function isXiaomiFamilyUa() {
  const ua = navigator.userAgent || "";
  return /Xiaomi|Redmi|POCO|MiuiBrowser|HyperOS/i.test(ua);
}

function chromeMajorVersion() {
  const m = String(navigator.userAgent || "").match(/Chrome\/(\d+)/i);
  return m ? Number(m[1]) : 0;
}


const ui = {
  support: $("supportBanner"),
  envInfo: $("envInfo"),
  permBtn: $("permBtn"),
  sppBtn: $("sppBtn"),
  simBtn: $("simBtn"),
  disconnectBtn: $("disconnectBtn"),
  helloBtn: $("helloBtn"),
  baudSelect: $("baudSelect"),
  deviceName: $("deviceName"),
  linkStatus: $("linkStatus"),
  protoStatus: $("protoStatus"),
  statusHint: $("statusHint"),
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

/** Показывать в UI / журнале (менять при заметных релизах PWA) */
const APP_BUILD = "2026.04.10-spp13";

/** @type {"serial" | "sim" | null} */
let mode = null;
/** @type {SerialPort | null} */
let serialPort = null;
/** @type {ReadableStreamDefaultReader | null} */
let serialReader = null;
/** @type {boolean} */
let serialReading = false;
/** @type {WebSocket | null} */
let simWs = null;
/** @type {FrameParser | null} */
let streamParser = null;

let mtuPayload = 180;
let maxFileSize = 0;
/** @type {File | null} */
let selectedFile = null;
let transferring = false;
let abortRequested = false;
/** Transport up (SPP/sim) but BleFiles HELLO succeeded */
let protocolReady = false;

/** @type {((msg: object) => void) | null} */
let pendingResolver = null;
/** @type {number | null} */
let pendingTimer = null;
/** @type {number | null} */
let pendingExpectType = null;

let deferredInstall = null;

function isConnected() {
  if (mode === "serial") return !!serialPort?.readable && !!serialPort?.writable;
  if (mode === "sim") return !!simWs && simWs.readyState === WebSocket.OPEN;
  return false;
}

function baudRate() {
  const q = Number(new URLSearchParams(location.search).get("baud"));
  if (q > 0) return q;
  return Number(ui.baudSelect?.value) || 115200;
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

function setProto(state, text) {
  if (!ui.protoStatus) return;
  ui.protoStatus.dataset.state = state;
  ui.protoStatus.textContent = text;
}

function setHint(text, kind = "info") {
  if (!ui.statusHint) return;
  if (!text) {
    ui.statusHint.hidden = true;
    ui.statusHint.textContent = "";
    return;
  }
  ui.statusHint.hidden = false;
  ui.statusHint.dataset.kind = kind;
  ui.statusHint.textContent = text;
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
  const serialOk = "serial" in navigator;
  const linked = isConnected();
  if (ui.permBtn) ui.permBtn.disabled = transferring;
  ui.sppBtn.disabled = !serialOk || linked || transferring;
  ui.simBtn.disabled = linked || transferring;
  ui.disconnectBtn.disabled = !mode;
  ui.helloBtn.disabled = !linked || transferring;
  ui.sendBtn.disabled = !(linked && protocolReady && selectedFile && !transferring);
  ui.abortBtn.disabled = !transferring;
  ui.fileInput.disabled = transferring;
  if (ui.baudSelect) ui.baudSelect.disabled = linked || transferring;
}

function platformLabel() {
  const ua = navigator.userAgent || "";
  if (/Android/i.test(ua)) return "Android";
  if (/Windows/i.test(ua)) return "Windows";
  if (/Mac OS X|Macintosh/i.test(ua)) return "macOS";
  if (/Linux/i.test(ua)) return "Linux";
  if (/iPhone|iPad|iPod/i.test(ua)) return "iOS";
  return "other";
}

function updateEnvInfo() {
  if (!ui.envInfo) return;
  const chromeVer = chromeMajorVersion();
  const serialOk = "serial" in navigator;
  const secure = window.isSecureContext;
  const parts = [
    `build ${APP_BUILD}`,
    platformLabel(),
    chromeVer ? `Chrome ${chromeVer}` : "не Chrome?",
    serialOk ? "Web Serial ✓" : "Web Serial ✗",
    secure ? "HTTPS ✓" : "не secure",
  ];
  if (isAndroidUa() && chromeVer && chromeVer < 138) {
    parts.push("нужен Chrome ≥138");
  }
  ui.envInfo.textContent = parts.join(" · ");
}

function checkSupport() {
  updateEnvInfo();
  const serialOk = "serial" in navigator;
  const secure = window.isSecureContext;
  const android = isAndroidUa();
  const chromeVer = chromeMajorVersion();

  if (!serialOk || !secure) {
    ui.support.hidden = false;
    ui.support.textContent = !secure
      ? "Нужен HTTPS (GitHub Pages) или localhost."
      : android
        ? "Web Serial нет. Откройте в Google Chrome (не WebView/Telegram), версия ≥ 138. Можно «Симулятор»."
        : "Web Serial нет в этом браузере. Нужен Chrome. Можно «Симулятор».";
  } else if (android) {
    ui.support.hidden = false;
    const verNote =
      chromeVer && chromeVer < 138
        ? ` Сейчас Chrome ${chromeVer} — для Serial over BT нужен ≥ 138.`
        : chromeVer
          ? ` Chrome ${chromeVer}.`
          : "";
    const oem = isXiaomiFamilyUa()
      ? " POCO/Xiaomi: часто режет BT у Chrome — сначала «Разрешение рядом», в настройках Chrome включите «Устройства поблизости» и Bluetooth; иногда нужен ещё доступ к геолокации."
      : "";
    ui.support.textContent =
      `Android:${verNote}${oem} Спарьте HC-05, отключите от ПК, нажмите «Разрешение рядом», затем «Подключить SPP». Baud = UART.`;
  } else {
    ui.support.hidden = false;
    ui.support.textContent =
      "Classic SPP: спарьте модуль в Bluetooth ОС, затем «Подключить SPP». Скорость UART = STM32/HC-05.";
  }
  refreshActions();
}

async function logSerialDiagnostics() {
  const ver = chromeMajorVersion();
  log(
    `diag: ${platformLabel()} · Chrome ${ver || "?"} · build ${APP_BUILD} · serial=${
      "serial" in navigator
    }`
  );
  try {
    const ports = await navigator.serial.getPorts();
    log(`diag: ранее выданных портов getPorts() = ${ports.length}`);
    for (let i = 0; i < ports.length; i++) {
      const info = ports[i].getInfo?.() || {};
      log(
        `diag: #${i} bt=${info.bluetoothServiceClassId ?? "—"} usb=${info.usbVendorId ?? "—"}`
      );
    }
  } catch (err) {
    log(`diag: getPorts() — ${err.message}`, "warn");
  }
  try {
    if (navigator.permissions?.query) {
      const st = await navigator.permissions.query({ name: "serial" });
      log(`diag: permissions.serial = ${st.state}`);
    }
  } catch (_) {
    log("diag: permissions.serial недоступен", "warn");
  }
}

function emptyPickerHelp() {
  const poco = isXiaomiFamilyUa()
    ? " UA: Xiaomi/POCO — вручную Chrome → Устройства поблизости + Bluetooth, без жёсткой экономии батареи. "
    : " ";
  setHint(
    `Список портов пуст. 1) «Разрешение рядом». 2) Настройки Chrome → Устройства поблизости (+ иногда Геолокация). 3) HC-05 не на ПК, в BT «подключён». 4) Chrome ≥138.${poco}Если на Samsung список есть, а на POCO пусто при том же Chrome — часто ограничение прошивки/Chrome Serial over BT, не кода сайта (chrome://device-log).`,
    "warn"
  );
  log(
    "Пустой picker: сначала «Разрешение рядом». Samsung✓ / POCO✗ при одном Chrome — типичный OEM/Serial-backend баг.",
    "warn"
  );
}

/** Сайт не может сам выдать Android «Устройства поблизости» — только спровоцировать диалог Chrome. */
function openChromeAppSettings() {
  if (!isAndroidUa()) {
    log("Настройки приложения Chrome — только на Android", "warn");
    return;
  }
  const pkg = "com.android.chrome";
  const intent = `intent:#Intent;action=android.settings.APPLICATION_DETAILS_SETTINGS;data=package:${pkg};end`;
  log(`Открываю настройки приложения ${pkg}…`);
  window.location.href = intent;
}

/**
 * Триггер системного разрешения Nearby devices / Bluetooth для Chrome:
 * Web Bluetooth requestDevice часто показывает диалог ОС (даже если HC-05 — Classic и в списке BLE его нет).
 */
async function requestNearbyPermission() {
  setHint(
    "Сейчас Chrome может спросить «Устройства поблизости» / Bluetooth. Разрешите. Потом закройте BLE-выбор (HC-05 там может не быть — это нормально) и жмите «Подключить SPP».",
    "ok"
  );
  log("Запрос разрешения «Устройства поблизости» через Web Bluetooth…");

  if (!navigator.bluetooth) {
    log("navigator.bluetooth нет — откройте разрешения Chrome вручную", "warn");
    openChromeAppSettings();
    return;
  }

  try {
    // Жест пользователя уже есть (клик по кнопке)
    await navigator.bluetooth.requestDevice({
      acceptAllDevices: true,
      optionalServices: ["generic_access", "battery_service"],
    });
    log("Web Bluetooth: выбор подтверждён — разрешение скорее выдано", "ok");
  } catch (err) {
    const name = err?.name || "";
    if (name === "NotFoundError") {
      log(
        "BLE-устройств не найдено — для HC-05 (Classic) так бывает. Диалог разрешения ОС мог уже пройти. Дальше: Подключить SPP.",
        "warn"
      );
    } else if (name === "NotAllowedError") {
      log(
        "Отменено или запрещено. Откройте настройки Chrome и вручную включите «Устройства поблизости».",
        "warn"
      );
      openChromeAppSettings();
      return;
    } else {
      log(`Web Bluetooth: ${err.message}`, "warn");
    }
  }

  setHint(
    "Если разрешение выдали — жмите «Подключить SPP». На POCO/Xiaomi при пустом списке откройте настройки Chrome (кнопка снова) и проверьте Nearby + Bluetooth; часть прошивок ломает Serial over BT в новых Chrome.",
    "warn"
  );
}

/**
 * Windows: COM + filter 0x1101.
 * Android: без filters; если уже был grant — можно взять getPorts().
 */
async function requestSerialPort() {
  await logSerialDiagnostics();
  const android = isAndroidUa();
  const ver = chromeMajorVersion();

  if (android && ver && ver < 138) {
    log(
      `Chrome ${ver} < 138: Serial over Bluetooth на Android почти наверняка пустой — обновите Chrome`,
      "error"
    );
  }

  try {
    const existing = await navigator.serial.getPorts();
    if (existing.length === 1) {
      log("Беру единственный ранее выданный порт (без окна выбора)", "ok");
      return existing[0];
    }
    if (existing.length > 1) {
      log(`Ранее выдано ${existing.length} порт(ов) — откроется окно выбора`, "warn");
    }
  } catch (_) {
    /* ignore */
  }

  if (android) {
    log("Android: requestPort() без filters", "warn");
    return navigator.serial.requestPort();
  }

  try {
    return await navigator.serial.requestPort({
      filters: [{ bluetoothServiceClassId: SPP_SERVICE_CLASS }],
    });
  } catch (err) {
    if (err.name !== "NotFoundError") throw err;
    log("Фильтр 0x1101 пуст — повтор без filters", "warn");
    return navigator.serial.requestPort();
  }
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

function clearPendingDisconnect() {
  if (!pendingResolver) return;
  const r = pendingResolver;
  clearPendingAck();
  r({ type: -1, error: "disconnected" });
}

async function writeFrame(channel, payload) {
  const frame = encodeFrame(channel, payload);
  if (mode === "sim") {
    if (!simWs || simWs.readyState !== WebSocket.OPEN) throw new Error("симулятор не подключён");
    simWs.send(frame);
    return;
  }
  if (mode === "serial") {
    if (!serialPort?.writable) throw new Error("SPP порт не открыт");
    const writer = serialPort.writable.getWriter();
    try {
      await writer.write(frame);
    } finally {
      writer.releaseLock();
    }
    return;
  }
  throw new Error("нет соединения");
}

async function writeControl(bytes) {
  await writeFrame(Stream.CHAN_CTRL, bytes);
}

async function writeDataPieces(bytes) {
  let offset = 0;
  while (offset < bytes.length) {
    if (abortRequested) throw new Error("Отменено");
    const end = Math.min(offset + mtuPayload, bytes.length);
    const slice = bytes.subarray(offset, end);
    await writeFrame(Stream.CHAN_DATA, slice);
    if (mode === "sim") await new Promise((r) => setTimeout(r, 0));
    offset = end;
  }
}

async function handshake() {
  setProto("connecting", "проверка…");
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
  protocolReady = true;
  setProto("ready", "готов");
  setHint(
    `Транспорт и протокол OK. Можно выбирать файл и жать «Отправить» (mtu ${mtuPayload}).`,
    "ok"
  );
  log(
    `Протокол OK: HELLO_ACK mtu_payload=${mtuPayload}, max_file=${maxFileSize || "∞"}, ver=${hello.protocolVersion}`,
    "ok"
  );
}

function markProtocolMissing(reason) {
  protocolReady = false;
  setProto("missing", "нет ответа");
  ui.mtuValue.textContent = "—";
  setHint(
    `SPP (Bluetooth serial) уже открыт — это нормально. Протокол BleFiles пока не отвечает: ${reason} Залейте firmware/BleFilesSPP на STM32 или жмите «Проверить протокол» после прошивки. Симулятор — для проверки без железа.`,
    "warn"
  );
}

function makeStreamParser() {
  return new FrameParser((channel, payload) => {
    if (channel === Stream.CHAN_CTRL) handleControlPayload(payload);
  });
}

function formatPortLabel(port, baud) {
  const info = port.getInfo?.() || {};
  const bt = info.bluetoothServiceClassId;
  if (bt != null && bt !== "") {
    if (typeof bt === "number") return `SPP 0x${bt.toString(16)} @ ${baud}`;
    const s = String(bt);
    if (/1101/i.test(s)) return `SPP @ ${baud}`;
    return `BT ${s.slice(0, 8)}… @ ${baud}`;
  }
  if (info.usbVendorId != null) {
    return `USB ${info.usbVendorId}:${info.usbProductId ?? "?"} @ ${baud}`;
  }
  return `serial @ ${baud}`;
}

/** Release locks and close — safe if already closed / open by another tab session. */
async function forceClosePort(port) {
  if (!port) return;
  serialReading = false;
  try {
    if (serialReader) {
      try {
        await serialReader.cancel();
      } catch (_) {
        /* ignore */
      }
      try {
        serialReader.releaseLock();
      } catch (_) {
        /* ignore */
      }
      serialReader = null;
    }
  } catch (_) {
    /* ignore */
  }
  try {
    if (port.readable?.locked) {
      try {
        const r = port.readable.getReader();
        try {
          await r.cancel();
        } finally {
          r.releaseLock();
        }
      } catch (_) {
        /* ignore */
      }
    }
  } catch (_) {
    /* ignore */
  }
  try {
    if (port.writable?.locked) {
      try {
        const w = port.writable.getWriter();
        try {
          await w.abort();
        } catch (_) {
          try {
            w.releaseLock();
          } catch (_) {
            /* ignore */
          }
        }
      } catch (_) {
        /* ignore */
      }
    }
  } catch (_) {
    /* ignore */
  }
  try {
    await port.close();
  } catch (_) {
    /* ignore */
  }
}

async function openPortWithRetry(port, baud) {
  try {
    await port.open({ baudRate: baud, bufferSize: 8192 });
  } catch (err) {
    const msg = String(err?.message || err);
    if (err?.name === "InvalidStateError" || /already open/i.test(msg)) {
      log("Порт уже открыт — закрываю и открываю снова…", "warn");
      await forceClosePort(port);
      await new Promise((r) => setTimeout(r, 150));
      await port.open({ baudRate: baud, bufferSize: 8192 });
      return;
    }
    throw err;
  }
}

async function serialReadLoop(port) {
  serialReading = true;
  while (serialReading && port.readable) {
    const reader = port.readable.getReader();
    serialReader = reader;
    try {
      while (true) {
        const { value, done } = await reader.read();
        if (done) break;
        if (value?.length) streamParser?.feed(value);
      }
    } catch (err) {
      if (serialReading) log(`SPP read: ${err.message}`, "warn");
      break;
    } finally {
      try {
        reader.releaseLock();
      } catch (_) {
        /* ignore */
      }
      if (serialReader === reader) serialReader = null;
    }
  }
  if (mode === "serial" && serialPort === port) {
    log("Транспорт SPP закрыт (порт/Bluetooth)", "warn");
    clearPendingDisconnect();
    if (transferring) abortRequested = true;
    serialPort = null;
    mode = null;
    streamParser = null;
    protocolReady = false;
    ui.deviceName.textContent = "—";
    ui.mtuValue.textContent = "—";
    setLink("idle", "нет");
    setProto("idle", "нет");
    setHint("");
    refreshActions();
  }
}

async function connectSerial() {
  if (!("serial" in navigator)) {
    log("Web Serial недоступен", "error");
    return;
  }
  if (transferring) return;

  // Drop previous half-open session before picking a port again
  if (serialPort) {
    await forceClosePort(serialPort);
    serialPort = null;
    mode = null;
  }

  const baud = baudRate();
  let port;
  try {
    log(`Запрос SPP / serial-порта (baud ${baud})…`);
    port = await requestSerialPort();
  } catch (err) {
    if (err.name === "NotAllowedError") {
      if (isAndroidUa()) emptyPickerHelp();
      else log("Подключение отменено", "warn");
      return;
    }
    log(`requestPort: ${err.message}`, "error");
    if (isAndroidUa()) emptyPickerHelp();
    return;
  }

  streamParser = makeStreamParser();
  protocolReady = false;
  setLink("connecting", "открытие…");
  setProto("idle", "ожидание");
  setHint("Открываю Web Serial / SPP…");
  ui.deviceName.textContent = "…";

  try {
    await openPortWithRetry(port, baud);
    serialPort = port;
    mode = "serial";
    const label = formatPortLabel(port, baud);
    ui.deviceName.textContent = label;
    setLink("spp", "открыт");
    log(`Транспорт SPP OK — порт открыт (${label})`, "ok");
    setHint(
      "Транспорт SPP открыт. Дальше проверка протокола BleFiles (HELLO)…",
      "ok"
    );
    serialReadLoop(port).catch(() => {});
    await new Promise((r) => setTimeout(r, 200));
    try {
      await handshake();
    } catch (protoErr) {
      const msg = String(protoErr?.message || protoErr);
      log(`Транспорт SPP работает, протокол пока молчит: ${msg}`, "warn");
      markProtocolMissing(
        msg.includes("Таймаут") || msg.includes("0x81")
          ? `нет HELLO_ACK на baud ${baud}. `
          : `${msg}. `
      );
      // порт оставляем открытым — SPP уже ок
    }
  } catch (err) {
    log(`Не удалось открыть SPP: ${err.message}`, "error");
    await forceClosePort(port);
    serialPort = null;
    mode = null;
    streamParser = null;
    protocolReady = false;
    setLink("idle", "нет");
    setProto("idle", "нет");
    setHint("SPP не открылся. Выберите порт ещё раз или проверьте сопряжение Bluetooth.", "warn");
    ui.deviceName.textContent = "—";
    ui.mtuValue.textContent = "—";
    refreshActions();
    return;
  }
  refreshActions();
}

function connectSim() {
  if (isConnected() || transferring) return;
  const url = simUrl();
  log(`Симулятор: ${url}`);
  setLink("connecting", "подключение…");
  mode = "sim";
  ui.deviceName.textContent = "Python STM32/SPP emu";

  const ws = new WebSocket(url);
  ws.binaryType = "arraybuffer";
  simWs = ws;
  streamParser = makeStreamParser();

  ws.addEventListener("open", async () => {
    try {
      setLink("spp", "симулятор");
      log("Транспорт симулятора OK", "ok");
      setHint("Симулятор на связи — проверяю протокол…", "ok");
      await handshake();
      refreshActions();
    } catch (err) {
      log(`Симулятор открыт, протокол: ${err.message}`, "warn");
      markProtocolMissing(`${err.message}. `);
      refreshActions();
    }
  });

  ws.addEventListener("message", (ev) => {
    streamParser?.feed(new Uint8Array(ev.data));
  });

  ws.addEventListener("close", () => {
    if (simWs !== ws) return;
    log("Симулятор отключён", "warn");
    setLink("idle", "нет");
    setProto("idle", "нет");
    setHint("");
    clearPendingDisconnect();
    if (transferring) abortRequested = true;
    simWs = null;
    streamParser = null;
    protocolReady = false;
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
    if (mode === "sim" && simWs) {
      const ws = simWs;
      simWs = null;
      ws.close();
    }
    if (mode === "serial" || serialPort) {
      const port = serialPort;
      serialPort = null;
      await forceClosePort(port);
    }
  } finally {
    mode = null;
    simWs = null;
    streamParser = null;
    serialPort = null;
    serialReader = null;
    serialReading = false;
    protocolReady = false;
    ui.deviceName.textContent = "—";
    ui.mtuValue.textContent = "—";
    setLink("idle", "нет");
    setProto("idle", "нет");
    setHint("");
    refreshActions();
  }
}

async function retryHello() {
  if (!isConnected() || transferring) return;
  try {
    log("Повторная проверка протокола (HELLO)…");
    await handshake();
  } catch (err) {
    log(`Протокол всё ещё не отвечает: ${err.message}`, "warn");
    markProtocolMissing(
      err.message.includes("Таймаут")
        ? "нет HELLO_ACK — прошивка BleFilesSPP / baud. "
        : `${err.message}. `
    );
  }
  refreshActions();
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
  if (!selectedFile || !isConnected() || !protocolReady || transferring) return;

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

ui.permBtn?.addEventListener("click", () =>
  requestNearbyPermission().catch((e) => log(e.message, "error"))
);
ui.sppBtn.addEventListener("click", () => connectSerial().catch((e) => log(e.message, "error")));
ui.simBtn.addEventListener("click", () => connectSim());
ui.disconnectBtn.addEventListener("click", () => disconnect());
ui.helloBtn.addEventListener("click", () => retryHello().catch((e) => log(e.message, "error")));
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
setLink("idle", "нет");
setProto("idle", "нет");
setHint("");
refreshActions();
