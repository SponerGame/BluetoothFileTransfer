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

## Подключение

```c
/* TX в SPP: ACK/ответы на телефон (PWA). 0 = ok */
static int my_write(void *user, uint8_t *packet, uint16_t size) {
  (void)user;
  return BtClassic_Write(packet, size);
}

/* RX из SPP: байты от телефона → приём файла */
void BtClassic_OnRx(uint8_t *packet, uint16_t size) {
  BleFilesSpp_OnPacket(&spp, packet, size);
}

BleFilesSpp spp;
BleFilesSppConfig cfg = {0};
cfg.write_packet = my_write;
cfg.file_open = ...;    /* открыть temp под имя файла */
cfg.file_write = ...;   /* дописать проверенный чанк */
cfg.file_commit = ...;  /* rename temp → финальный файл */
cfg.file_abort = ...;   /* удалить temp при сбое */
cfg.max_payload = 512;
BleFilesSpp_Init(&spp, &cfg);
```

`write_packet` — один полный кадр наружу; `OnPacket` — входящий поток с PWA.

## Телефон / PWA

Classic SPP в Chrome — через **Web Serial** (`Подключить SPP` на сайте).  
Спарьте модуль с ОС, baud = UART STM32. Android: Chrome ~138+.  
Симулятор — без железа. Native RFCOMM — см. `android/SppSenderNotes.md`.
