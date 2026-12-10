# Android / Classic SPP

## Предпочтительно: Web Serial в Chrome

С **Chrome ≥ 138** на Android Classic SPP доступен через `navigator.serial`.

1. Открывать **только в Google Chrome** (не WebView Telegram/VK).
2. Chrome ≥ 138; разрешение **«Устройства поблизости»** для Chrome (Android 12+).
3. Спарьте HC-05 в настройках Bluetooth; **отключите от Windows-ПК** (одно SPP-соединение).
4. После сопряжения иногда нужен выкл/вкл Bluetooth на телефоне (обновить SDP).
5. На сайте «Подключить SPP» — на Android код вызывает `requestPort()` **без** `filters`  
   (строгий `bluetoothServiceClassId: 0x1101` на Android часто даёт пустой список).
6. Baud = UART STM32/HC-05.

Native RFCOMM — только если Web Serial недоступен.

## Native RFCOMM (запасной путь)

Минимальный путь:

1. `BluetoothAdapter` → найти bonded-устройство (модуль STM32/HC-05).
2. `device.createRfcommSocketToServiceRecord(UUID.fromString("00001101-0000-1000-8000-00805F9B34FB"))` — стандартный SPP UUID.
3. `socket.connect()`, взять `OutputStream` / `InputStream`.
4. Слайть/читать **те же кадры**, что в PROTOCOL.md § Stream / `protocol.js` (`encodeFrame` / парсер).
5. Логика сессии = как в `app.js` (`HELLO` → `BEGIN` → чанки → `END`).

PWA в репозитории полезна как UI+протокол по WebSocket-симулятору; для продакшена Classic перенеси `protocol.js` в Android (Kotlin/JS через WebView с native bridge, или чистый Kotlin).
