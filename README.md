# BleFiles

PWA для GitHub Pages: передача файла с Android-телефона на **ESP32 по BLE** (Web Bluetooth).

- Клиент: этот репозиторий (статический сайт)
- Протокол: [PROTOCOL.md](./PROTOCOL.md) — форматы пакетов, ACK, SHA-256 чанков и файла
- Требования: **Chrome на Android**, сайт по **HTTPS**

## Быстрый старт (GitHub Pages)

1. Создайте репозиторий и залейте содержимое этой папки в ветку `main` (или `gh-pages`).
2. Settings → Pages → Source: Deploy from a branch → `main` / `/ (root)`.
3. Откройте `https://<user>.github.io/<repo>/` на телефоне в Chrome.
4. «Установить» — опционально (PWA).
5. На ESP32 должна крутиться прошивка с GATT из PROTOCOL.md.

## Локальная проверка (без ESP32)

Эмулятор принимает тот же протокол v1 и сохраняет файл в `emulator/received/`.

```bash
# 1) автотест протокола (client ↔ receiver в одном процессе)
uv run python emulator/test_protocol.py

# 2) HTTP (PWA) + WebSocket-эмулятор ESP32
uv run python emulator/dev_server.py
```

Откройте http://127.0.0.1:8000/ → **Симулятор** → выберите файл → **Отправить**.

Реальный BLE на десктопе обычно недоступен; на Android — кнопка **Подключить ESP32**.

## Как пользоваться

1. На ESP32: advertising имени вроде `BleFiles-ESP` + service UUID из протокола.
2. В приложении: **Подключить ESP32** → выбрать устройство.
3. Выбрать файл → **Отправить**.
4. Смотреть прогресс и журнал (BEGIN / CHUNK_ACK / END_ACK).

## Структура

| файл | назначение |
|------|------------|
| `index.html` / `styles.css` / `app.js` | UI и логика передачи |
| `protocol.js` | сборка/разбор пакетов v1 |
| `sw.js` / `manifest.webmanifest` | PWA offline shell |
| `PROTOCOL.md` | спецификация для прошивки |
| `firmware/BleFiles/` | Arduino-библиотека приёмника для ESP32 |

## ESP32 (Arduino)

```text
firmware/BleFiles/          ← скопировать в Arduino/libraries/BleFiles
  examples/ReceiveToLittleFS
  examples/ReceiveToSD
```

```cpp
#include <LittleFS.h>
#include <BleFiles.h>

BleFilesReceiver bleFiles;

void setup() {
  LittleFS.begin(true);
  bleFiles.setFileSystem(LittleFS);
  bleFiles.onComplete([](const char *n, const char *p) {
    Serial.printf("got %s\n", n);
  });
  bleFiles.begin("BleFiles-ESP");
}
```

## UUID (кратко)

- Service `bf100000-1a2b-3c4d-5e6f-7a8b9c0d1e2f`
- Control `bf100001-…` (write + notify)
- Data `bf100002-…` (write / write-without-response)
