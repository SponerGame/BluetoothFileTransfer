# BleFiles (ESP32 Arduino library)

Приёмник протокола **BleFiles v1** по BLE GATT. Сохраняет файл в LittleFS / SPIFFS / SD после проверки SHA-256 чанков и всего файла.

Спецификация: [`../../PROTOCOL.md`](../../PROTOCOL.md)

## Установка

Скопируй эту папку в:

`Документы/Arduino/libraries/BleFiles`

Или в Arduino IDE: **Sketch → Include Library → Add .ZIP Library…** (зазиповать `BleFiles`).

Нужен **arduino-esp32** core.

## Минимальный пример

```cpp
#include <LittleFS.h>
#include <BleFiles.h>

BleFilesReceiver bleFiles;

void setup() {
  Serial.begin(115200);
  LittleFS.begin(true);
  bleFiles.setFileSystem(LittleFS);
  bleFiles.onComplete([](const char *name, const char *path) {
    Serial.printf("received %s at %s\n", name, path);
  });
  bleFiles.begin("BleFiles-ESP");
}

void loop() {}
```

Готовые скетчи: `examples/ReceiveToLittleFS`, `examples/ReceiveToSD`.

## API

| метод | смысл |
|--------|--------|
| `setFileSystem(fs)` | LittleFS / SPIFFS / SD |
| `begin(name)` / `begin(cfg)` | GATT + advertising |
| `onComplete(cb)` | файл принят (`name`, полный `path`) |
| `onError(cb)` | ошибка / hash mismatch |
| `setMaxFileSize` / `setMaxChunkSize` | лимиты |
| `isTransferring()` | идёт сессия |

Файлы пишутся в `inboxDir` (по умолчанию `/inbox`), сначала `/.name.part`, затем rename.
