# BleFiles

Передача файла на **STM32** по **Bluetooth Classic SPP**.

- Протокол: [PROTOCOL.md](./PROTOCOL.md)
- Прошивка: [`firmware/BleFilesSPP`](./firmware/BleFilesSPP) — C, API `(uint8_t *packet, uint16_t size)`
- PWA: Web Serial (Chrome) + симулятор для отладки
- Android: [android/SppSenderNotes.md](./android/SppSenderNotes.md)

> В браузере Classic SPP — через **Web Serial** после сопряжения HC-05 с ОС.

## STM32

```c
cfg.write_packet = BtClassic_Write;   /* int (uint8_t *packet, uint16_t size) */

void BtClassic_OnRx(uint8_t *packet, uint16_t size) {
  BleFilesSpp_OnPacket(&spp, packet, size);
}
```

См. `firmware/BleFilesSPP/README.md` и `examples/stm32_spp_fatfs_glue.c`.

## Локальная проверка

```bash
uv run python emulator/test_protocol.py
uv run python emulator/dev_server.py
```

http://127.0.0.1:8000/ → **Симулятор** или **Подключить SPP**.

## Структура

| путь | назначение |
|------|------------|
| `firmware/BleFilesSPP/` | STM32 / Classic SPP |
| `PROTOCOL.md` | спецификация |
| `app.js` / `protocol.js` | PWA (Web Serial + sim) |
| `emulator/` | Python receiver + WS |
| `android/` | заметки RFCOMM / Web Serial |
