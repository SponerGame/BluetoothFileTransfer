/**
 * BleFiles over Bluetooth Classic — STM32 / portable C.
 *
 * Под вашу абстракцию записи/чтения:
 *   write(uint8_t *packet, uint16_t size)
 *   on_rx (uint8_t *packet, uint16_t size) → BleFilesSpp_OnPacket()
 *
 * Кадр (LE), один packet = один полный кадр на TX:
 *   0xBF 0x53 | channel:u8 | length:u16 | payload[length] | xor:u8
 *   channel 0 = Control, 1 = Data
 *
 * RX может приходить кусками (UART) или целыми буферами — парсер потоковый.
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

/** Макс. размер одного исходящего packet (header 5 + payload + xor 1). */
#define BLE_FILES_SPP_MAX_PACKET (5u + BLE_FILES_SPP_MAX_FRAME + 1u)

#define BLE_FILES_SPP_SYNC0 0xBFu
#define BLE_FILES_SPP_SYNC1 0x53u
#define BLE_FILES_SPP_CH_CTRL 0x00u
#define BLE_FILES_SPP_CH_DATA 0x01u

/**
 * Запись в Classic BT / ваш транспорт.
 * Ровно как у вас: один буфер + длина. return 0 = ok, иначе ошибка.
 */
typedef int (*BleFilesSppWritePacketFn)(void *user, uint8_t *packet, uint16_t size);

typedef int (*BleFilesSppFileOpenFn)(void *user, const char *name, uint32_t size);
typedef int (*BleFilesSppFileWriteFn)(void *user, const uint8_t *data, uint32_t len);
typedef int (*BleFilesSppFileCommitFn)(void *user, const char *name);
typedef int (*BleFilesSppFileAbortFn)(void *user);
typedef void (*BleFilesSppCompleteFn)(void *user, const char *name);
typedef void (*BleFilesSppErrorFn)(void *user, const char *message);

typedef struct BleFilesSppConfig {
  void *user;
  /** Обязательно: ваш BtClassic_Write(packet, size). */
  BleFilesSppWritePacketFn write_packet;
  BleFilesSppFileOpenFn file_open;
  BleFilesSppFileWriteFn file_write;
  BleFilesSppFileCommitFn file_commit;
  BleFilesSppFileAbortFn file_abort;
  BleFilesSppCompleteFn on_complete;
  BleFilesSppErrorFn on_error;
  uint32_t max_file_size;  /* 0 → 2 MiB */
  uint16_t max_chunk_size; /* 0 → BLE_FILES_SPP_MAX_CHUNK */
  uint16_t max_payload;    /* 0 → 512; в HELLO_ACK как mtu_payload */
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
  uint8_t tx_packet[BLE_FILES_SPP_MAX_PACKET];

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

/**
 * RX из вашего Classic-стека (тот же контракт, что write):
 *   void on_bt_rx(uint8_t *packet, uint16_t size) {
 *     BleFilesSpp_OnPacket(&spp, packet, size);
 *   }
 */
void BleFilesSpp_OnPacket(BleFilesSpp *ctx, uint8_t *packet, uint16_t size);

/** Алиасы, если удобнее другое имя / const-буфер / побайтный UART. */
void BleFilesSpp_Accept(BleFilesSpp *ctx, const uint8_t *data, uint32_t len);
void BleFilesSpp_AcceptByte(BleFilesSpp *ctx, uint8_t b);

int BleFilesSpp_IsBusy(const BleFilesSpp *ctx);

#ifdef __cplusplus
}
#endif

#endif /* BLE_FILES_SPP_H */
