/**
 * Склейка BleFilesSPP с вашей абстракцией Classic BT:
 *   int  BtWrite(uint8_t *packet, uint16_t size);
 *   void BtOnRx (uint8_t *packet, uint16_t size);  // ваш колбэк RX
 *
 * И с FatFS. Вставьте в Cube-проект (пример — не компилируется сам).
 */

#if 0

#include "ble_files_spp.h"
#include "fatfs.h"

/* --- ваши символы из проекта --- */
extern int BtClassic_Write(uint8_t *packet, uint16_t size);
/* вызывайте BleFilesSpp_OnPacket из вашего RX, см. ниже */

static BleFilesSpp g_spp;
static FIL g_tmp;
static char g_tmp_path[96];

/* TX: ровно ваш контракт (uint8_t*, uint16_t) */
static int spp_write_packet(void *user, uint8_t *packet, uint16_t size) {
  (void)user;
  return BtClassic_Write(packet, size); /* 0 = ok */
}

static int spp_file_open(void *user, const char *name, uint32_t size) {
  (void)user;
  (void)size;
  snprintf(g_tmp_path, sizeof(g_tmp_path), "0:/inbox/.%s.part", name);
  f_mkdir("0:/inbox");
  if (f_open(&g_tmp, g_tmp_path, FA_CREATE_ALWAYS | FA_WRITE) != FR_OK) return -1;
  return 0;
}

static int spp_file_write(void *user, const uint8_t *data, uint32_t len) {
  (void)user;
  UINT bw = 0;
  if (f_write(&g_tmp, data, len, &bw) != FR_OK || bw != len) return -1;
  return 0;
}

static int spp_file_commit(void *user, const char *name) {
  (void)user;
  char final_path[96];
  f_close(&g_tmp);
  snprintf(final_path, sizeof(final_path), "0:/inbox/%s", name);
  f_unlink(final_path);
  return f_rename(g_tmp_path, final_path) == FR_OK ? 0 : -1;
}

static int spp_file_abort(void *user) {
  (void)user;
  f_close(&g_tmp);
  if (g_tmp_path[0]) f_unlink(g_tmp_path);
  g_tmp_path[0] = 0;
  return 0;
}

static void spp_done(void *user, const char *name) {
  (void)user;
  (void)name;
}

void BleFilesApp_Init(void) {
  BleFilesSppConfig cfg = {0};
  cfg.write_packet = spp_write_packet;
  cfg.file_open = spp_file_open;
  cfg.file_write = spp_file_write;
  cfg.file_commit = spp_file_commit;
  cfg.file_abort = spp_file_abort;
  cfg.on_complete = spp_done;
  cfg.max_payload = 512;
  cfg.max_chunk_size = 4096;
  BleFilesSpp_Init(&g_spp, &cfg);
}

/**
 * ВАШ RX из Bluetooth Classic — тот же уровень API:
 * когда стек отдал буфер, просто прокиньте сюда.
 */
void BtClassic_OnRx(uint8_t *packet, uint16_t size) {
  BleFilesSpp_OnPacket(&g_spp, packet, size);
}

#endif
