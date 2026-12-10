# BleFiles Protocol v1

Передача файла на **STM32** по **Bluetooth Classic SPP** (байтный поток) с прогрессом и SHA-256.

Прошивка: [`firmware/BleFilesSPP`](./firmware/BleFilesSPP).

- endianness: **little-endian**
- хэш: **SHA-256** (32 байта)
- кодировка имён: **UTF-8**

Клиент в браузере: **Web Serial** после сопряжения модуля с ОС (`navigator.serial`, Chrome desktop / Android).  
Симулятор (WebSocket) — отладка без железа.

---

## 1. Stream framing (SPP)

Один байтовый поток. **TX: один `write(packet, size)` = один полный кадр.**

```
offset  size  field
0       1     sync0 = 0xBF
1       1     sync1 = 0x53
2       1     channel          // 0=Control, 1=Data
3       2     length           // u16 LE
5       N     payload
5+N     1     xor              // XOR(channel, length_lo, length_hi, payload…)
```

| channel | содержимое payload |
|---------|-------------------|
| `0x00` | Control (HELLO/BEGIN/…/ACK) |
| `0x01` | Сырые байты чанка (кусок ≤ `mtu_payload`) |

После `CHUNK_META` идут Data-кадры суммарно на `length` байт чанка, затем `CHUNK_ACK`.

Умолчания: `mtu_payload` = **512**, `chunk_size` = **2048**.

---

## 2. Роли Control / Data

**Control** — HELLO, BEGIN, CHUNK_META, END, ABORT и ACK/ERROR.  
**Data** — только байты чанка (channel=1).

---

## 3. Формат Control-сообщения

```
offset  size  field
0       1     type
1       N     payload
```

Целостность — SHA-256 чанка и файла. Неизвестный `type` → `ERROR` (`0x8F`).

| type | направление | имя |
|------|-------------|-----|
| `0x01` | phone → MCU | `HELLO` |
| `0x02` | phone → MCU | `BEGIN` |
| `0x03` | phone → MCU | `CHUNK_META` |
| `0x04` | phone → MCU | `END` |
| `0x05` | phone → MCU | `ABORT` |
| `0x81` | MCU → phone | `HELLO_ACK` |
| `0x82` | MCU → phone | `BEGIN_ACK` |
| `0x83` | MCU → phone | `CHUNK_ACK` |
| `0x84` | MCU → phone | `END_ACK` |
| `0x8F` | MCU → phone | `ERROR` |

---

## 4. Поля сообщений

### `0x01 HELLO`

```
0  1  type = 0x01
1  1  protocol_version = 1
```

### `0x81 HELLO_ACK`

```
0  1  type = 0x81
1  1  protocol_version
2  2  mtu_payload        // макс. байт payload в одном Data-кадре
4  4  max_file_size
8  1  status             // 0 = ready
```

### `0x02 BEGIN`

```
0   1   type = 0x02
1   4   file_size
5   2   chunk_size
7   4   chunk_count      // ceil(file_size/chunk_size); 0 если файл пустой
11  32  file_sha256
43  1   name_len         // 1…64
44  L   name             // UTF-8
```

### `0x82 BEGIN_ACK`

```
0  1  type = 0x82
1  1  status   // 0 ok, 1 too big, 2 no space, 3 bad name, 4 busy
```

### `0x03 CHUNK_META`

```
0  1   type = 0x03
1  4   index
5  2   length
7  32  chunk_sha256
```

Далее Data-кадры с ровно `length` байт.

### `0x83 CHUNK_ACK`

```
0  1  type = 0x83
1  4  index
5  1  status   // 0 ok, 1 hash mismatch (retry), 2 bad index, 3 write error
```

### `0x04 END` / `0x84 END_ACK`

```
END:     type=0x04

END_ACK:
0   1   type = 0x84
1   1   status          // 0 ok, 1 file hash mismatch, 2 incomplete
2   32  file_sha256_device
```

### `0x05 ABORT` / `0x8F ERROR`

```
ABORT: type=0x05

ERROR:
0  1  type = 0x8F
1  1  code
2  1  msg_len
3  M  msg
```

---

## 5. Диаграмма

```
Phone                         STM32 (SPP)
  |-- SPP / Web Serial ------->|
  |-- HELLO ------------------>|
  |<--------------- HELLO_ACK --|
  |-- BEGIN ------------------>|
  |<--------------- BEGIN_ACK --|
  |  for each chunk:            |
  |-- CHUNK_META ------------->|
  |-- Data frame(s) ---------->|
  |<--------------- CHUNK_ACK --|
  |-- END -------------------->|
  |<----------------- END_ACK --|
```

---

## 6. Алгоритм на STM32 (псевдокод)

```
on packet bytes (stream parser → Control/Data):

HELLO → send HELLO_ACK

BEGIN (IDLE):
  open temp; file_hasher = sha256(); state = TRANSFER
  BEGIN_ACK(0|error)

CHUNK_META (TRANSFER):
  if index != expected: CHUNK_ACK(index, 2)
  else prepare chunk_buf/hasher; state = CHUNK

Data (CHUNK):
  append to chunk_buf; when full:
    if chunk hash ok → write file, file_hasher.update, expected++, CHUNK_ACK(0)
    else discard buf, CHUNK_ACK(1)
  state = TRANSFER

END (TRANSFER):
  compare file hash; commit or abort temp; END_ACK

ABORT → cleanup; IDLE
```

Чанк в файл и в `file_hasher` — **только после** совпадения SHA-256 чанка.

---

## 7. Клиент (PWA)

| параметр | значение |
|----------|----------|
| protocol_version | `1` |
| chunk_size | `2048` |
| max retries на чанк | `3` |
| timeout на ACK | `10` с |
| max name_len | `64` |

---

## 8. Чеклист прошивки

1. Classic SPP: `write_packet(uint8_t*, uint16_t)` + RX → `BleFilesSpp_OnPacket`.  
2. FatFS (или свои) колбэки open/write/commit/abort.  
3. HELLO → HELLO_ACK с `mtu_payload`.  
4. BEGIN → temp → BEGIN_ACK.  
5. CHUNK_META + Data → hash → CHUNK_ACK.  
6. END → file hash → END_ACK.  
7. ABORT/ERROR → cleanup.
