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

## Подключение (ваш API `uint8_t*`, `uint16_t`)

```c
/* TX — как BtClassic_Write(packet, size) */
static int my_write(void *user, uint8_t *packet, uint16_t size) {
  (void)user;
  return BtClassic_Write(packet, size); /* 0 = ok */
}

/* RX — из колбэка стека */
void BtClassic_OnRx(uint8_t *packet, uint16_t size) {
  BleFilesSpp_OnPacket(&spp, packet, size);
}

BleFilesSpp spp;
BleFilesSppConfig cfg = {0};
cfg.write_packet = my_write;
cfg.file_open = ...;
cfg.file_write = ...;
cfg.file_commit = ...;
cfg.file_abort = ...;
cfg.max_payload = 512;
BleFilesSpp_Init(&spp, &cfg);
```

Библиотека сама собирает кадр BleFiles в один `packet` и один раз вызывает `write_packet`.  
На приёме `OnPacket` кормит потоковый парсер (можно отдавать куски UART или целые буферы BT).

## Телефон / PWA

Classic SPP в Chrome — через **Web Serial** (`Подключить SPP` на сайте), не через Web Bluetooth.  
Спарьте модуль с ОС, baud = UART STM32. Android: Chrome ~138+.  
Симулятор — без железа. Native RFCOMM — запасной вариант, см. `android/SppSenderNotes.md`.
