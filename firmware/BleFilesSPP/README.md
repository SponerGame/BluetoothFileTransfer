# BleFilesSPP — STM32 + Bluetooth Classic (SPP)

Портативная C-библиотека приёма файлов по **байтному потоку SPP** (HC-05/HC-06 и т.п. на UART).

Сообщения Control/Data те же, что в [`PROTOCOL.md`](../../PROTOCOL.md), но поверх stream-framing (один UART).

## Framing

```
0xBF 0x53 | channel:u8 | length:u16 LE | payload[length] | xor:u8
```

| channel | смысл |
|---------|--------|
| `0x00` | Control (HELLO/BEGIN/CHUNK_META/END/ABORT и ACK) |
| `0x01` | Data (сырые байты чанка) |

`xor` = XOR от `channel`, двух байт `length` и всего `payload`.

## Файлы

| файл | роль |
|------|------|
| `Inc/ble_files_spp.h` | API |
| `Src/ble_files_spp.c` | парсер + протокол |
| `Src/ble_files_sha256.c` | SHA-256 (без mbedTLS) |
| `examples/stm32_spp_fatfs_glue.c` | пример UART + FatFS |

## Подключение в CubeIDE

1. Скопируй `Inc` / `Src` в проект (или добавь пути).
2. Include path → `.../BleFilesSPP/Inc`
3. В UART RX (IT/DMA) вызывай `BleFilesSpp_Accept` / `AcceptByte`
4. Реализуй колбэки FS + `tx` как в example

```c
BleFilesSpp spp;
BleFilesSppConfig cfg = {0};
cfg.tx = my_uart_tx;
cfg.file_open = ...;
cfg.file_write = ...;
cfg.file_commit = ...;
cfg.file_abort = ...;
cfg.max_payload = 512;
BleFilesSpp_Init(&spp, &cfg);
```

## Важно про телефон / PWA

**Web Bluetooth не умеет Bluetooth Classic / SPP.**  
Браузерный клиент в этом репозитории ходит в **симулятор** (тот же framing) для проверки протокола.  
На реальном телефоне нужен клиент с `BluetoothSocket` (RFCOMM/SPP) — см. `android/SppSenderNotes.md`.
