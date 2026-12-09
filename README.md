# BleFiles

Передача файла на **STM32** по **Bluetooth Classic SPP** (прозрачный UART: HC-05 и т.п.).

- Протокол: [PROTOCOL.md](./PROTOCOL.md) — Control/Data + SHA-256 чанков/файла + **stream framing**
- Прошивка: [`firmware/BleFilesSPP`](./firmware/BleFilesSPP) — C-библиотека под STM32/CubeIDE + FatFS
- Проверка без железа: PWA-симулятор + Python emulator (тот же framing)
- Android Classic: [android/SppSenderNotes.md](./android/SppSenderNotes.md)

> **Web Bluetooth ≠ Classic SPP.** Страница на GitHub Pages не подключится к HC-05.  
> Она нужна для отладки протокола через симулятор; на устройстве — STM32 lib + native SPP-клиент.

## STM32

Скопируй `firmware/BleFilesSPP` в проект, см. `firmware/BleFilesSPP/README.md` и `examples/stm32_spp_fatfs_glue.c`.

```c
BleFilesSpp spp;
BleFilesSpp_Init(&spp, &cfg);          // tx + FatFS callbacks
BleFilesSpp_AcceptByte(&spp, byte);    // из UART RX
```

## Локальная проверка

```bash
uv run python emulator/test_protocol.py
uv run python emulator/dev_server.py
```

Открой http://127.0.0.1:8000/ → **Симулятор** → файл → **Отправить**.  
Принятые файлы: `emulator/received/`.

## GitHub Pages

Settings → Pages → branch `main` / root.  
Сайт: симулятор протокола, не замена SPP на телефоне.

## Структура

| путь | назначение |
|------|------------|
| `firmware/BleFilesSPP/` | STM32 / SPP приёмник |
| `PROTOCOL.md` | спецификация |
| `app.js` / `protocol.js` | UI + framing (симулятор) |
| `emulator/` | Python receiver + WS |
| `firmware/BleFiles/` | опциональный ESP32 BLE GATT |
| `android/` | заметки по RFCOMM-клиенту |
