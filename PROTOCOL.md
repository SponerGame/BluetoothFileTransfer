# BleFiles Protocol v1

Минимальный протокол передачи файла на MCU с прогрессом и SHA-256.

**Основной транспорт (этот проект):** Bluetooth **Classic SPP** (байтный поток UART) → **STM32**  
(`firmware/BleFilesSPP`).

- endianness: **little-endian**
- хэш: **SHA-256** (32 байта)
- кодировка имён: **UTF-8**

> **Web Bluetooth** Classic SPP не умеет.  
> **Web Serial API** — умеет: после сопряжения модуля с ОС Chrome видит RFCOMM/SPP  
> (`navigator.serial.requestPort`, desktop 117+, Android ~138+).  
> Симулятор (WebSocket) — для отладки без железа.

---

## 0. Stream framing (SPP / UART)

Один байтовый поток. Кадр:

```
offset  size  field
0       1     sync0 = 0xBF
1       1     sync1 = 0x53
2       1     channel          // 0=Control, 1=Data
3       2     length           // u16 LE, длина payload
5       N     payload
5+N     1     xor              // XOR(channel, length_lo, length_hi, payload…)
```

| channel | содержимое payload |
|---------|-------------------|
| `0x00` | Control-сообщение (см. ниже) |
| `0x01` | Сырые байты текущего чанка (кусок ≤ `mtu_payload` из HELLO_ACK) |

Семантика Control/Data как у логических каналов: после `CHUNK_META` идут Data-кадры суммарно на `length` байт чанка, затем ждём `CHUNK_ACK`.

Рекомендуемые умолчания SPP: `mtu_payload` / max Data payload = **512**, `chunk_size` = **2048**.

---

## 1. Альтернатива: BLE GATT (не основной путь)

| Роль | UUID |
|------|------|
| Service | `bf100000-1a2b-3c4d-5e6f-7a8b9c0d1e2f` |
| Control (write + notify) | `bf100001-1a2b-3c4d-5e6f-7a8b9c0d1e2f` |
| Data (write / write-without-response) | `bf100002-1a2b-3c4d-5e6f-7a8b9c0d1e2f` |

На BLE framing §0 **не нужен**: Control и Data — разные характеристики.  
Библиотека ESP32: `firmware/BleFiles` (legacy/опционально).

---

## 2. Роли Control / Data

**Control** — HELLO, BEGIN, CHUNK_META, END, ABORT и все ACK/ERROR.  
**Data** — только байты чанка (на SPP — в кадрах channel=1).

---

## 3. Общий формат Control-сообщения

```
offset  size  field
0       1     type
1       N     payload (зависит от type)
```

Нет magic, нет CRC на уровне Control: целостность данных — через SHA-256 чанка и файла.  
Если ESP32 получил неизвестный `type` — ответить `ERROR` (`0x8F`).

### Типы сообщений

| type | направление | имя |
|------|-------------|-----|
| `0x01` | phone → ESP | `HELLO` |
| `0x02` | phone → ESP | `BEGIN` |
| `0x03` | phone → ESP | `CHUNK_META` |
| `0x04` | phone → ESP | `END` |
| `0x05` | phone → ESP | `ABORT` |
| `0x81` | ESP → phone | `HELLO_ACK` |
| `0x82` | ESP → phone | `BEGIN_ACK` |
| `0x83` | ESP → phone | `CHUNK_ACK` |
| `0x84` | ESP → phone | `END_ACK` |
| `0x8F` | ESP → phone | `ERROR` |

---

## 4. Поля сообщений

### `0x01 HELLO` (phone → ESP)

```
offset  size  field
0       1     type = 0x01
1       1     protocol_version = 1
```

Клиент шлёт сразу после подписки на notify.

### `0x81 HELLO_ACK` (ESP → phone)

```
offset  size  field
0       1     type = 0x81
1       1     protocol_version   // должен быть 1
2       2     mtu_payload        // макс. байт за одну запись в Data (и макс. Control payload+1)
4       4     max_file_size      // байт; 0 = без лимита на стороне протокола
8       1     status             // 0 = ready
```

`mtu_payload` — это **полезная нагрузка одной GATT Write**, не ATT MTU целиком.  
Пример: ATT MTU = 247 → обычно `mtu_payload = 244` (минус 3 байта ATT header). Безопасный дефолт на ESP, если MTU ещё не ясен: `180`.

### `0x02 BEGIN` (phone → ESP)

```
offset  size  field
0       1     type = 0x02
1       4     file_size          // u32, байт
5       2     chunk_size         // u16, байт; рекомендуемо 1024…4096
7       4     chunk_count        // u32 = ceil(file_size / chunk_size); для пустого файла = 0
11      32    file_sha256        // SHA-256 всего файла
43      1     name_len           // 1…64
44      L     name               // UTF-8, без '\0'
```

Правила:

- последний чанк может быть короче `chunk_size`;
- `chunk_count = 0` только если `file_size = 0`;
- имя без path-separator’ов (`/`, `\`); ESP может отвергнуть `ERROR`.

### `0x82 BEGIN_ACK` (ESP → phone)

```
offset  size  field
0       1     type = 0x82
1       1     status
```

| status | смысл |
|--------|--------|
| `0` | ок, ждать чанки |
| `1` | файл слишком большой |
| `2` | нет места / ошибка FS |
| `3` | плохое имя |
| `4` | занято другой передачей |

При `status ≠ 0` сессия не начата.

### `0x03 CHUNK_META` (phone → ESP)

```
offset  size  field
0       1     type = 0x03
1       4     index              // u32, с 0
5       2     length             // u16, длина следующих данных чанка
7       32    chunk_sha256       // SHA-256 именно этих `length` байт
```

Сразу после `CHUNK_META` клиент пишет в **Data** ровно `length` байт (несколькими write’ами по ≤ `mtu_payload`).  
Порядок чанков строго возрастающий: `0 .. chunk_count-1`.  
Повтор того же `index` допускается только после `CHUNK_ACK` с ошибкой хэша (retry).

### `0x83 CHUNK_ACK` (ESP → phone)

```
offset  size  field
0       1     type = 0x83
1       4     index              // какой чанк подтверждается
5       1     status
```

| status | смысл | действие клиента |
|--------|--------|------------------|
| `0` | ok, хэш совпал | следующий чанк |
| `1` | hash mismatch | повторить тот же чанк (META + Data) |
| `2` | unexpected index / state | ABORT или переподключение |
| `3` | write/FS error | ABORT |

ESP считает SHA-256 по принятым байтам Data и сравнивает с `chunk_sha256` из META.  
ACK шлётся **только после** приёма ровно `length` байт (или при невозможности продолжить).

### `0x04 END` (phone → ESP)

```
offset  size  field
0       1     type = 0x04
```

Шлётся после успешного ACK последнего чанка (или сразу после BEGIN_ACK, если файл пустой).

### `0x84 END_ACK` (ESP → phone)

```
offset  size  field
0       1     type = 0x84
1       1     status
2       32    file_sha256_device // SHA-256 файла, посчитанный на ESP
```

| status | смысл |
|--------|--------|
| `0` | ok, хэш файла совпал с BEGIN |
| `1` | hash mismatch |
| `2` | incomplete / внутренняя ошибка |

При `status = 0` файл считается принятым (можно закрыть/переименовать temp → final).

### `0x05 ABORT` (phone → ESP)

```
offset  size  field
0       1     type = 0x05
```

Сброс текущей сессии. ESP удаляет незаконченный temp-файл и снова готов к `HELLO`/`BEGIN`.

### `0x8F ERROR` (ESP → phone)

```
offset  size  field
0       1     type = 0x8F
1       1     code
2       1     msg_len            // 0…80
3       M     msg                // UTF-8, человекочитаемо
```

Произвольная ошибка вне ACK-статусов. После ERROR сессия считается разорванной на логическом уровне.

---

## 5. Диаграмма сессии

```
Phone                         ESP32
  |-- connect + subscribe ----->|
  |-- HELLO ------------------>|
  |<--------------- HELLO_ACK --|
  |-- BEGIN ------------------>|
  |<--------------- BEGIN_ACK --|
  |                             |
  |  for index in 0..N-1:       |
  |-- CHUNK_META ------------->|
  |-- Data write(s) ---------->|  (ровно length байт)
  |<--------------- CHUNK_ACK --|
  |   (если status=1 → retry)   |
  |                             |
  |-- END -------------------->|
  |<----------------- END_ACK --|
  |-- disconnect (optional) --->|
```

---

## 6. Алгоритм на ESP32 (псевдокод)

```
state = IDLE
expected_index = 0
bytes_in_chunk = 0
chunk_len = 0
chunk_hasher = null
file_hasher = null
tmp = null

on Control write(buf):
  type = buf[0]
  if type == HELLO:
    notify HELLO_ACK(ver=1, mtu_payload, max_file_size, status=0)
    return

  if type == BEGIN and state == IDLE:
    parse meta; open tmp for write
    file_hasher = sha256()
    expected_index = 0
    state = TRANSFER
    notify BEGIN_ACK(0)  // или код ошибки
    return

  if type == CHUNK_META and state == TRANSFER:
    index, length, want_hash = parse
    if index != expected_index: notify CHUNK_ACK(index, 2); return
    chunk_len = length
    bytes_in_chunk = 0
    chunk_hasher = sha256()
    pending_hash = want_hash
    state = CHUNK
    return

  if type == END and state == TRANSFER:
    digest = file_hasher.finalize()
    ok = (digest == begin.file_sha256) and (expected_index == begin.chunk_count)
    if ok: finalize tmp
    else: delete tmp
    notify END_ACK(status, digest)
    state = IDLE
    return

  if type == ABORT:
    cleanup(); state = IDLE; return

  notify ERROR(...)

on Data write(bytes):
  if state != CHUNK: ignore or ERROR
  append bytes to chunk_ram_buffer
  chunk_hasher.update(bytes)
  bytes_in_chunk += len(bytes)
  if bytes_in_chunk > chunk_len: ERROR / ABORT
  if bytes_in_chunk == chunk_len:
    if chunk_hasher.finalize() == pending_hash:
      append chunk_ram_buffer to tmp_file
      file_hasher.update(chunk_ram_buffer)
      expected_index += 1
      notify CHUNK_ACK(index, 0)
    else:
      discard chunk_ram_buffer   // file_hasher и tmp_file не трогаем
      notify CHUNK_ACK(index, 1)
    state = TRANSFER
```

Важно: при `CHUNK_ACK status=1` ни файл, ни `file_hasher` не должны включать битый чанк.  
Пишите чанк в RAM, а на диск / в общий SHA-256 файла — только после совпадения хэша чанка.

---

## 7. Параметры по умолчанию (клиент PWA)

| параметр | значение |
|----------|----------|
| protocol_version | `1` |
| chunk_size | `2048` байт |
| max retries на чанк | `3` |
| timeout на ACK | `10` секунд |
| max name_len | `64` |

Прогресс UI:

```
bytes_sent = sum(успешно ACK’нутых чанков) + байты текущего чанка, уже записанные в Data
percent = file_size == 0 ? 100 : floor(100 * bytes_sent / file_size)
```

---

## 8. Ограничения BLE / Web Bluetooth

- Работает в **Chrome/Edge на Android** (HTTPS обязателен — GitHub Pages подходит).
- iOS Safari Web Bluetooth **не поддерживает**.
- Выбор устройства только из user gesture (`requestDevice`).
- Write-without-response может теряться на некоторых стеках — при массовых потерях клиент уменьшает очередь / использует write-with-response.
- Не используйте классический Bluetooth (BR/EDR); только **BLE GATT**.

---

## 9. Быстрый чеклист прошивки

1. GATT service + Control(notify/write) + Data(write/write_nr).  
2. Advertising с service UUID и именем.  
3. HELLO → HELLO_ACK с реальным `mtu_payload`.  
4. BEGIN → открыть temp, BEGIN_ACK.  
5. CHUNK_META + Data → проверить SHA-256 чанка → CHUNK_ACK.  
6. END → проверить SHA-256 файла → END_ACK, закрыть файл.  
7. ABORT/ERROR → cleanup.
