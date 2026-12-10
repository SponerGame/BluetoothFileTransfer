# Android / Classic SPP

## Предпочтительно: Web Serial в Chrome

С **Chrome ≥ 138** на Android Classic SPP доступен через `navigator.serial`.

1. Открывать **только в Google Chrome** (не WebView Telegram/VK).
2. Chrome ≥ 138. На сайте сначала **«Разрешение рядом»** (триггерит системный диалог через Web Bluetooth),  
   либо вручную: Приложения → Chrome → **Устройства поблизости** (+ иногда Геолокация).
3. Спарьте HC-05; **отключите от Windows-ПК**.
4. Выкл/вкл Bluetooth; в списке BT телефон «подключён» к HC-05.
5. «Подключить SPP» — `requestPort()` без filters.
6. Baud = UART STM32/HC-05.

**Samsung ок, POCO пусто** при одном Chrome: часто OEM/бэкенд Serial over BT в Chrome, не баг сайта.  
Смотрите `chrome://device-log` (Serial / Bluetooth). На Xiaomi отключите жёсткую экономию батареи для Chrome.

Native RFCOMM — только если Web Serial недоступен.

## Native RFCOMM (запасной путь)

Минимальный путь:

1. `BluetoothAdapter` → найти bonded-устройство (модуль STM32/HC-05).
2. `device.createRfcommSocketToServiceRecord(UUID.fromString("00001101-0000-1000-8000-00805F9B34FB"))` — стандартный SPP UUID.
3. `socket.connect()`, взять `OutputStream` / `InputStream`.
4. Слайть/читать **те же кадры**, что в PROTOCOL.md § Stream / `protocol.js` (`encodeFrame` / парсер).
5. Логика сессии = как в `app.js` (`HELLO` → `BEGIN` → чанки → `END`).

PWA в репозитории полезна как UI+протокол по WebSocket-симулятору; для продакшена Classic перенеси `protocol.js` в Android (Kotlin/JS через WebView с native bridge, или чистый Kotlin).
