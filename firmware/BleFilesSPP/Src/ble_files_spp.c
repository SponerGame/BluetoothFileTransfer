#include "ble_files_spp.h"

#include <string.h>

void BleFilesSha256_Init(void *ctx_mem);
void BleFilesSha256_Update(void *ctx_mem, const uint8_t *data, uint32_t len);
void BleFilesSha256_Final(void *ctx_mem, uint8_t hash[32]);

static uint16_t cfg_max_payload(const BleFilesSpp *ctx) {
  return ctx->cfg.max_payload ? ctx->cfg.max_payload : 512u;
}

static uint16_t cfg_max_chunk(const BleFilesSpp *ctx) {
  uint16_t v = ctx->cfg.max_chunk_size ? ctx->cfg.max_chunk_size : (uint16_t)BLE_FILES_SPP_MAX_CHUNK;
  if (v > BLE_FILES_SPP_MAX_CHUNK) v = (uint16_t)BLE_FILES_SPP_MAX_CHUNK;
  return v;
}

static uint32_t cfg_max_file(const BleFilesSpp *ctx) {
  return ctx->cfg.max_file_size ? ctx->cfg.max_file_size : (2u * 1024u * 1024u);
}

/** Собирает полный кадр в tx_packet[] и отдаёт одним write_packet(packet, size). */
static int send_frame(BleFilesSpp *ctx, uint8_t channel, const uint8_t *payload, uint16_t length) {
  uint16_t total;
  uint8_t xorv;
  uint8_t *pkt;

  if (!ctx->cfg.write_packet) return -1;
  if (length > BLE_FILES_SPP_MAX_FRAME) return -1;

  total = (uint16_t)(5u + length + 1u);
  pkt = ctx->tx_packet;
  pkt[0] = BLE_FILES_SPP_SYNC0;
  pkt[1] = BLE_FILES_SPP_SYNC1;
  pkt[2] = channel;
  pkt[3] = (uint8_t)(length & 0xff);
  pkt[4] = (uint8_t)((length >> 8) & 0xff);
  if (length) memcpy(pkt + 5, payload, length);

  xorv = (uint8_t)(channel ^ pkt[3] ^ pkt[4]);
  for (uint16_t i = 0; i < length; ++i) xorv ^= payload[i];
  pkt[5 + length] = xorv;

  return ctx->cfg.write_packet(ctx->cfg.user, pkt, total);
}

static void send_ctrl(BleFilesSpp *ctx, const uint8_t *pkt, uint16_t len) {
  (void)send_frame(ctx, BLE_FILES_SPP_CH_CTRL, pkt, len);
}

static void send_hello_ack(BleFilesSpp *ctx, uint8_t status) {
  uint8_t pkt[9];
  uint16_t mtu = cfg_max_payload(ctx);
  uint32_t maxf = cfg_max_file(ctx);
  pkt[0] = 0x81;
  pkt[1] = 1;
  pkt[2] = (uint8_t)(mtu & 0xff);
  pkt[3] = (uint8_t)((mtu >> 8) & 0xff);
  memcpy(pkt + 4, &maxf, 4);
  pkt[8] = status;
  send_ctrl(ctx, pkt, 9);
}

static void send_begin_ack(BleFilesSpp *ctx, uint8_t status) {
  uint8_t pkt[2] = {0x82, status};
  send_ctrl(ctx, pkt, 2);
}

static void send_chunk_ack(BleFilesSpp *ctx, uint32_t index, uint8_t status) {
  uint8_t pkt[6];
  pkt[0] = 0x83;
  memcpy(pkt + 1, &index, 4);
  pkt[5] = status;
  send_ctrl(ctx, pkt, 6);
}

static void send_end_ack(BleFilesSpp *ctx, uint8_t status, const uint8_t hash[32]) {
  uint8_t pkt[34];
  pkt[0] = 0x84;
  pkt[1] = status;
  memcpy(pkt + 2, hash, 32);
  send_ctrl(ctx, pkt, 34);
}

static void send_error(BleFilesSpp *ctx, uint8_t code, const char *msg) {
  uint8_t pkt[3 + 80];
  size_t n = 0;
  if (msg) {
    while (msg[n] && n < 80) ++n;
  }
  pkt[0] = 0x8F;
  pkt[1] = code;
  pkt[2] = (uint8_t)n;
  if (n) memcpy(pkt + 3, msg, n);
  send_ctrl(ctx, pkt, (uint16_t)(3 + n));
  if (ctx->cfg.on_error && msg) ctx->cfg.on_error(ctx->cfg.user, msg);
}

static int name_ok(const char *name, uint8_t len) {
  if (!len) return 0;
  for (uint8_t i = 0; i < len; ++i) {
    if (name[i] == '/' || name[i] == '\\' || name[i] == '\0') return 0;
  }
  return 1;
}

static void abort_file(BleFilesSpp *ctx) {
  if (ctx->cfg.file_abort) ctx->cfg.file_abort(ctx->cfg.user);
}

void BleFilesSpp_Reset(BleFilesSpp *ctx) {
  abort_file(ctx);
  ctx->state = BLE_FILES_SPP_IDLE;
  ctx->sync_seen = 0;
  ctx->hdr_got = 0;
  ctx->got = 0;
  ctx->length = 0;
  ctx->expected_index = 0;
  ctx->bytes_in_chunk = 0;
  ctx->chunk_len = 0;
  ctx->file_sha_on = 0;
  ctx->chunk_sha_on = 0;
  ctx->file_name[0] = '\0';
}

void BleFilesSpp_Init(BleFilesSpp *ctx, const BleFilesSppConfig *cfg) {
  memset(ctx, 0, sizeof(*ctx));
  if (cfg) ctx->cfg = *cfg;
  ctx->state = BLE_FILES_SPP_IDLE;
}

int BleFilesSpp_IsBusy(const BleFilesSpp *ctx) {
  return ctx->state != BLE_FILES_SPP_IDLE;
}

static void handle_hello(BleFilesSpp *ctx) { send_hello_ack(ctx, 0); }

static void handle_begin(BleFilesSpp *ctx, const uint8_t *data, uint16_t len) {
  uint32_t file_size;
  uint16_t chunk_size;
  uint32_t chunk_count;
  uint8_t name_len;

  if (ctx->state != BLE_FILES_SPP_IDLE) {
    send_begin_ack(ctx, 4);
    return;
  }
  if (len < 44) {
    send_begin_ack(ctx, 3);
    return;
  }

  memcpy(&file_size, data + 1, 4);
  memcpy(&chunk_size, data + 5, 2);
  memcpy(&chunk_count, data + 7, 4);
  memcpy(ctx->expect_file_hash, data + 11, 32);
  name_len = data[43];

  if (name_len == 0 || name_len > BLE_FILES_SPP_MAX_NAME || len < (uint16_t)(44u + name_len)) {
    send_begin_ack(ctx, 3);
    return;
  }
  if (!name_ok((const char *)(data + 44), name_len)) {
    send_begin_ack(ctx, 3);
    return;
  }
  if (file_size > cfg_max_file(ctx)) {
    send_begin_ack(ctx, 1);
    return;
  }
  if (chunk_size == 0 || chunk_size > cfg_max_chunk(ctx)) {
    send_begin_ack(ctx, 1);
    return;
  }

  memcpy(ctx->file_name, data + 44, name_len);
  ctx->file_name[name_len] = '\0';
  ctx->file_size = file_size;
  ctx->chunk_size = chunk_size;
  ctx->chunk_count = chunk_count;
  ctx->expected_index = 0;

  if (!ctx->cfg.file_open || ctx->cfg.file_open(ctx->cfg.user, ctx->file_name, file_size) != 0) {
    send_begin_ack(ctx, 2);
    return;
  }

  BleFilesSha256_Init(ctx->sha_file_ctx);
  ctx->file_sha_on = 1;
  ctx->state = BLE_FILES_SPP_TRANSFER;
  send_begin_ack(ctx, 0);
}

static void handle_chunk_meta(BleFilesSpp *ctx, const uint8_t *data, uint16_t len) {
  uint32_t index;
  uint16_t length;

  if (ctx->state != BLE_FILES_SPP_TRANSFER) {
    send_error(ctx, 2, "not in transfer");
    return;
  }
  if (len < 39) {
    send_error(ctx, 2, "short CHUNK_META");
    return;
  }

  memcpy(&index, data + 1, 4);
  memcpy(&length, data + 5, 2);
  if (index != ctx->expected_index) {
    send_chunk_ack(ctx, index, 2);
    return;
  }
  if (length > cfg_max_chunk(ctx)) {
    send_chunk_ack(ctx, index, 3);
    return;
  }

  ctx->current_index = index;
  ctx->chunk_len = length;
  ctx->bytes_in_chunk = 0;
  memcpy(ctx->expect_chunk_hash, data + 7, 32);
  BleFilesSha256_Init(ctx->sha_chunk_ctx);
  ctx->chunk_sha_on = 1;
  ctx->state = BLE_FILES_SPP_CHUNK;
}

static void handle_data(BleFilesSpp *ctx, const uint8_t *data, uint16_t len) {
  uint8_t digest[32];

  if (ctx->state != BLE_FILES_SPP_CHUNK || len == 0) return;

  if (ctx->bytes_in_chunk + len > ctx->chunk_len) {
    send_chunk_ack(ctx, ctx->current_index, 3);
    BleFilesSpp_Reset(ctx);
    return;
  }

  memcpy(ctx->chunk_buf + ctx->bytes_in_chunk, data, len);
  BleFilesSha256_Update(ctx->sha_chunk_ctx, data, len);
  ctx->bytes_in_chunk += len;
  if (ctx->bytes_in_chunk < ctx->chunk_len) return;

  BleFilesSha256_Final(ctx->sha_chunk_ctx, digest);
  ctx->chunk_sha_on = 0;

  if (memcmp(digest, ctx->expect_chunk_hash, 32) != 0) {
    ctx->state = BLE_FILES_SPP_TRANSFER;
    send_chunk_ack(ctx, ctx->current_index, 1);
    return;
  }

  if (!ctx->cfg.file_write ||
      ctx->cfg.file_write(ctx->cfg.user, ctx->chunk_buf, ctx->chunk_len) != 0) {
    send_chunk_ack(ctx, ctx->current_index, 3);
    BleFilesSpp_Reset(ctx);
    return;
  }

  BleFilesSha256_Update(ctx->sha_file_ctx, ctx->chunk_buf, ctx->chunk_len);
  ctx->expected_index++;
  ctx->state = BLE_FILES_SPP_TRANSFER;
  send_chunk_ack(ctx, ctx->current_index, 0);
}

static void handle_end(BleFilesSpp *ctx) {
  uint8_t digest[32];
  uint8_t status = 0;

  if (ctx->state != BLE_FILES_SPP_TRANSFER) {
    send_error(ctx, 2, "END in bad state");
    return;
  }

  memset(digest, 0, 32);
  if (ctx->file_sha_on) {
    BleFilesSha256_Final(ctx->sha_file_ctx, digest);
    ctx->file_sha_on = 0;
  }

  if (ctx->expected_index != ctx->chunk_count) status = 2;
  else if (memcmp(digest, ctx->expect_file_hash, 32) != 0) status = 1;

  if (status == 0) {
    if (!ctx->cfg.file_commit || ctx->cfg.file_commit(ctx->cfg.user, ctx->file_name) != 0) {
      status = 2;
      abort_file(ctx);
    }
  } else {
    abort_file(ctx);
  }

  send_end_ack(ctx, status, digest);

  if (status == 0 && ctx->cfg.on_complete) {
    ctx->cfg.on_complete(ctx->cfg.user, ctx->file_name);
  } else if (status != 0 && ctx->cfg.on_error) {
    ctx->cfg.on_error(ctx->cfg.user, status == 1 ? "file hash mismatch" : "incomplete");
  }

  ctx->state = BLE_FILES_SPP_IDLE;
  ctx->file_name[0] = '\0';
}

static void handle_control(BleFilesSpp *ctx, const uint8_t *data, uint16_t len) {
  if (!data || len < 1) return;
  switch (data[0]) {
    case 0x01:
      handle_hello(ctx);
      break;
    case 0x02:
      handle_begin(ctx, data, len);
      break;
    case 0x03:
      handle_chunk_meta(ctx, data, len);
      break;
    case 0x04:
      handle_end(ctx);
      break;
    case 0x05:
      BleFilesSpp_Reset(ctx);
      break;
    default:
      send_error(ctx, 1, "unknown type");
      break;
  }
}

static void frame_done(BleFilesSpp *ctx, uint8_t xor_byte) {
  uint8_t expect = ctx->xor_acc;
  /* xor_acc already includes channel+len+payload; compare to trailing byte */
  if (xor_byte != expect) {
    /* resync: ignore bad frame */
    ctx->sync_seen = 0;
    ctx->hdr_got = 0;
    ctx->got = 0;
    return;
  }

  if (ctx->channel == BLE_FILES_SPP_CH_CTRL) {
    handle_control(ctx, ctx->payload, ctx->length);
  } else if (ctx->channel == BLE_FILES_SPP_CH_DATA) {
    handle_data(ctx, ctx->payload, ctx->length);
  }

  ctx->sync_seen = 0;
  ctx->hdr_got = 0;
  ctx->got = 0;
}

void BleFilesSpp_AcceptByte(BleFilesSpp *ctx, uint8_t b) {
  if (ctx->sync_seen == 0) {
    if (b == BLE_FILES_SPP_SYNC0) ctx->sync_seen = 1;
    return;
  }
  if (ctx->sync_seen == 1) {
    if (b == BLE_FILES_SPP_SYNC1) {
      ctx->sync_seen = 2;
      ctx->hdr_got = 0;
      ctx->got = 0;
    } else if (b == BLE_FILES_SPP_SYNC0) {
      ctx->sync_seen = 1;
    } else {
      ctx->sync_seen = 0;
    }
    return;
  }

  /* header: channel + len_le (3 bytes) */
  if (ctx->hdr_got < 3) {
    if (ctx->hdr_got == 0) {
      ctx->channel = b;
      ctx->xor_acc = b;
    } else if (ctx->hdr_got == 1) {
      ctx->length = b;
      ctx->xor_acc ^= b;
    } else {
      ctx->length |= (uint16_t)b << 8;
      ctx->xor_acc ^= b;
      if (ctx->length > BLE_FILES_SPP_MAX_FRAME ||
          (ctx->channel == BLE_FILES_SPP_CH_DATA && ctx->length > cfg_max_payload(ctx))) {
        ctx->sync_seen = 0;
        ctx->hdr_got = 0;
        return;
      }
      ctx->got = 0;
    }
    ctx->hdr_got++;
    return;
  }

  if (ctx->got < ctx->length) {
    ctx->payload[ctx->got++] = b;
    ctx->xor_acc ^= b;
    return;
  }

  /* checksum byte */
  frame_done(ctx, b);
}

void BleFilesSpp_Accept(BleFilesSpp *ctx, const uint8_t *data, uint32_t len) {
  for (uint32_t i = 0; i < len; ++i) BleFilesSpp_AcceptByte(ctx, data[i]);
}

void BleFilesSpp_OnPacket(BleFilesSpp *ctx, uint8_t *packet, uint16_t size) {
  if (!packet || size == 0) return;
  BleFilesSpp_Accept(ctx, packet, size);
}
