# Android / Classic SPP

## Предпочтительно: Web Serial в Chrome

С **Chrome ~138+** на Android Classic SPP доступен через `navigator.serial`  
(то же, что кнопка **Подключить SPP** на сайте):

1. Спарьте HC-05/модуль в настройках Bluetooth Android.
2. Откройте PWA по HTTPS.
3. «Подключить SPP» → выберите устройство (фильтр UUID `0x1101`).
4. Baud должен совпасть с UART STM32 (часто 9600 или 115200).

Native RFCOMM нужен только если Web Serial недоступен (старый Chrome / не Chrome).

## Native RFCOMM (запасной путь)

Минимальный путь:

1. `BluetoothAdapter` → найти bonded-устройство (модуль STM32/HC-05).
2. `device.createRfcommSocketToServiceRecord(UUID.fromString("00001101-0000-1000-8000-00805F9B34FB"))` — стандартный SPP UUID.
3. `socket.connect()`, взять `OutputStream` / `InputStream`.
4. Слайть/читать **те же кадры**, что в PROTOCOL.md § Stream / `protocol.js` (`encodeFrame` / парсер).
5. Логика сессии = как в `app.js` (`HELLO` → `BEGIN` → чанки → `END`).

PWA в репозитории полезна как UI+протокол по WebSocket-симулятору; для продакшена Classic перенеси `protocol.js` в Android (Kotlin/JS через WebView с native bridge, или чистый Kotlin).
