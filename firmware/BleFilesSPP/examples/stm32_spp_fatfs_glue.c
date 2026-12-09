/**
 * Пример склейки BleFilesSPP ↔ STM32 HAL UART (модуль BT Classic SPP) ↔ FatFS.
 *
 * Не компилируется сам по себе — скопируй куски в свой CubeIDE project:
 *  - добавь Inc/ в Include Paths
 *  - добавь Src/ble_files_spp.c и Src/ble_files_sha256.c в билд
 *
 * Типичный модуль: HC-05/HC-06/BT04 на USART (после пары SPP это прозрачный UART).
 */

#if 0 /* пример — включи в своём main.c */

#include "ble_files_spp.h"
#include "fatfs.h"
#include "usart.h"

static BleFilesSpp g_spp;
static FIL g_tmp;
static char g_tmp_path[96];
static uint8_t g_uart_rx;

static int spp_tx(void *user, const uint8_t *data, uint32_t len) {
  (void)user;
  return HAL_UART_Transmit(&huart1, (uint8_t *)data, len, 1000) == HAL_OK ? 0 : -1;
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
  if (f_rename(g_tmp_path, final_path) != FR_OK) return -1;
  return 0;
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
  /* printf("file ok: %s\n", name); */
}

void BleFilesApp_Init(void) {
  BleFilesSppConfig cfg = {0};
  cfg.tx = spp_tx;
  cfg.file_open = spp_file_open;
  cfg.file_write = spp_file_write;
  cfg.file_commit = spp_file_commit;
  cfg.file_abort = spp_file_abort;
  cfg.on_complete = spp_done;
  cfg.max_payload = 512;
  cfg.max_chunk_size = 4096;
  cfg.max_file_size = 2 * 1024 * 1024;
  BleFilesSpp_Init(&g_spp, &cfg);

  HAL_UART_Receive_IT(&huart1, &g_uart_rx, 1);
}

void HAL_UART_RxCpltCallback(UART_HandleTypeDef *huart) {
  if (huart->Instance == USART1) {
    BleFilesSpp_AcceptByte(&g_spp, g_uart_rx);
    HAL_UART_Receive_IT(&huart1, &g_uart_rx, 1);
  }
}

#endif
