/**
 * BleFiles over Bluetooth Classic SPP (byte stream) — STM32 / portable C.
 *
 * Frame (LE):
 *   0xBF 0x53 | channel:u8 | length:u16 | payload[length] | xor:u8
 *   xor = XOR of channel, length_lo, length_hi, payload...
 *   channel 0 = Control (PROTOCOL.md messages)
 *   channel 1 = Data
 *
 * RX: BleFilesSpp_Accept() / AcceptByte() from UART IRQ or DMA half-complete.
 * TX ACKs: cfg->tx().
 */
#ifndef BLE_FILES_SPP_H
#define BLE_FILES_SPP_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifndef BLE_FILES_SPP_MAX_CHUNK
#define BLE_FILES_SPP_MAX_CHUNK 4096u
#endif

#ifndef BLE_FILES_SPP_MAX_FRAME
#define BLE_FILES_SPP_MAX_FRAME 1024u
#endif

#ifndef BLE_FILES_SPP_MAX_NAME
#define BLE_FILES_SPP_MAX_NAME 64u
#endif

#define BLE_FILES_SPP_SYNC0 0xBFu
#define BLE_FILES_SPP_SYNC1 0x53u
#define BLE_FILES_SPP_CH_CTRL 0x00u
#define BLE_FILES_SPP_CH_DATA 0x01u

typedef int (*BleFilesSppTxFn)(void *user, const uint8_t *data, uint32_t len);
typedef int (*BleFilesSppFileOpenFn)(void *user, const char *name, uint32_t size);
typedef int (*BleFilesSppFileWriteFn)(void *user, const uint8_t *data, uint32_t len);
typedef int (*BleFilesSppFileCommitFn)(void *user, const char *name);
typedef int (*BleFilesSppFileAbortFn)(void *user);
typedef void (*BleFilesSppCompleteFn)(void *user, const char *name);
typedef void (*BleFilesSppErrorFn)(void *user, const char *message);

typedef struct BleFilesSppConfig {
  void *user;
  BleFilesSppTxFn tx;
  BleFilesSppFileOpenFn file_open;
  BleFilesSppFileWriteFn file_write;
  BleFilesSppFileCommitFn file_commit;
  BleFilesSppFileAbortFn file_abort;
  BleFilesSppCompleteFn on_complete;
  BleFilesSppErrorFn on_error;
  uint32_t max_file_size;  /* 0 → 2 MiB */
  uint16_t max_chunk_size; /* 0 → BLE_FILES_SPP_MAX_CHUNK */
  uint16_t max_payload;    /* 0 → 512; advertised in HELLO_ACK */
} BleFilesSppConfig;

typedef enum BleFilesSppState {
  BLE_FILES_SPP_IDLE = 0,
  BLE_FILES_SPP_TRANSFER,
  BLE_FILES_SPP_CHUNK
} BleFilesSppState;

typedef struct BleFilesSpp {
  BleFilesSppConfig cfg;
  BleFilesSppState state;

  uint8_t sync_seen;
  uint8_t channel;
  uint16_t length;
  uint16_t got;
  uint8_t hdr_got;
  uint8_t payload[BLE_FILES_SPP_MAX_FRAME];
  uint8_t xor_acc;

  uint32_t file_size;
  uint16_t chunk_size;
  uint32_t chunk_count;
  uint32_t expected_index;
  uint8_t expect_file_hash[32];
  char file_name[BLE_FILES_SPP_MAX_NAME + 1];

  uint32_t chunk_len;
  uint32_t bytes_in_chunk;
  uint32_t current_index;
  uint8_t expect_chunk_hash[32];
  uint8_t chunk_buf[BLE_FILES_SPP_MAX_CHUNK];

  uint8_t sha_file_ctx[112];
  uint8_t sha_chunk_ctx[112];
  uint8_t file_sha_on;
  uint8_t chunk_sha_on;
} BleFilesSpp;

void BleFilesSpp_Init(BleFilesSpp *ctx, const BleFilesSppConfig *cfg);
void BleFilesSpp_Reset(BleFilesSpp *ctx);
void BleFilesSpp_Accept(BleFilesSpp *ctx, const uint8_t *data, uint32_t len);
void BleFilesSpp_AcceptByte(BleFilesSpp *ctx, uint8_t b);
int BleFilesSpp_IsBusy(const BleFilesSpp *ctx);

#ifdef __cplusplus
}
#endif

#endif /* BLE_FILES_SPP_H */
