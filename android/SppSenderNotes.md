# Android-клиент для BleFiles over SPP

Web-страница **не** подключится к HC-05/SPP. Нужен native RFCOMM.

Минимальный путь:

1. `BluetoothAdapter` → найти bonded-устройство (модуль STM32/HC-05).
2. `device.createRfcommSocketToServiceRecord(UUID.fromString("00001101-0000-1000-8000-00805F9B34FB"))` — стандартный SPP UUID.
3. `socket.connect()`, взять `OutputStream` / `InputStream`.
4. Слайть/читать **те же кадры**, что в PROTOCOL.md § Stream / `protocol.js` (`encodeFrame` / парсер).
5. Логика сессии = как в `app.js` (`HELLO` → `BEGIN` → чанки → `END`).

PWA в репозитории полезна как UI+протокол по WebSocket-симулятору; для продакшена Classic перенеси `protocol.js` в Android (Kotlin/JS через WebView с native bridge, или чистый Kotlin).
