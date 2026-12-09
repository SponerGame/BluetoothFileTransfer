#pragma once

#include <Arduino.h>
#include <FS.h>

#include <functional>

#ifndef BLEFILES_MAX_CHUNK_DEFAULT
#define BLEFILES_MAX_CHUNK_DEFAULT 4096
#endif

#ifndef BLEFILES_MAX_NAME
#define BLEFILES_MAX_NAME 64
#endif

/** GATT UUIDs — must match PROTOCOL.md / PWA */
static const char *BLEFILES_SERVICE_UUID = "bf100000-1a2b-3c4d-5e6f-7a8b9c0d1e2f";
static const char *BLEFILES_CONTROL_UUID = "bf100001-1a2b-3c4d-5e6f-7a8b9c0d1e2f";
static const char *BLEFILES_DATA_UUID = "bf100002-1a2b-3c4d-5e6f-7a8b9c0d1e2f";

struct BleFilesConfig {
  const char *deviceName = "BleFiles-ESP";
  /** Directory on the FS where finished files are stored (no trailing slash). */
  const char *inboxDir = "/inbox";
  uint32_t maxFileSize = 2 * 1024 * 1024;
  uint16_t maxChunkSize = BLEFILES_MAX_CHUNK_DEFAULT;
  uint16_t preferredMtu = 247;
  bool startAdvertising = true;
};

using BleFilesCompleteCb = std::function<void(const char *name, const char *path)>;
using BleFilesErrorCb = std::function<void(const char *message)>;

/**
 * ESP32 BLE receiver for BleFiles protocol v1.
 *
 * Typical use:
 *   #include <LittleFS.h>
 *   #include <BleFiles.h>
 *   BleFilesReceiver rx;
 *   void setup() {
 *     LittleFS.begin(true);
 *     rx.setFileSystem(LittleFS);
 *     rx.begin();
 *   }
 */
class BleFilesReceiver {
 public:
  BleFilesReceiver() = default;
  ~BleFilesReceiver();

  void setFileSystem(fs::FS &fs) { _fs = &fs; }
  void setConfig(const BleFilesConfig &cfg) { _cfg = cfg; }
  void setMaxFileSize(uint32_t bytes) { _cfg.maxFileSize = bytes; }
  void setMaxChunkSize(uint16_t bytes) { _cfg.maxChunkSize = bytes; }
  void onComplete(BleFilesCompleteCb cb) { _onComplete = cb; }
  void onError(BleFilesErrorCb cb) { _onError = cb; }

  /** Start BLE GATT server + advertising. Returns false on failure. */
  bool begin(const BleFilesConfig &cfg);
  bool begin(const char *deviceName = "BleFiles-ESP");
  void end();

  /** Optional; currently no polling needed. */
  void loop() {}

  bool isTransferring() const;
  const char *deviceName() const { return _cfg.deviceName; }
  uint16_t mtuPayload() const { return _mtuPayload; }

  // Internal — called from BLE callbacks
  void _onConnect(uint16_t connId);
  void _onDisconnect();
  void _onControlWrite(const uint8_t *data, size_t len);
  void _onDataWrite(const uint8_t *data, size_t len);

 private:
  enum class State : uint8_t { Idle, Transfer, Chunk };

  BleFilesConfig _cfg;
  fs::FS *_fs = nullptr;
  BleFilesCompleteCb _onComplete;
  BleFilesErrorCb _onError;

  void *_server = nullptr;  // BLEServer*
  void *_control = nullptr;
  void *_data = nullptr;
  bool _started = false;

  State _state = State::Idle;
  uint16_t _mtuPayload = 180;
  uint16_t _connId = 0;

  uint32_t _fileSize = 0;
  uint16_t _chunkSize = 0;
  uint32_t _chunkCount = 0;
  uint32_t _expectedIndex = 0;
  uint8_t _expectFileHash[32]{};
  char _fileName[BLEFILES_MAX_NAME + 1]{};
  char _tmpPath[96]{};
  char _finalPath[96]{};

  uint32_t _chunkLen = 0;
  uint32_t _bytesInChunk = 0;
  uint32_t _currentIndex = 0;
  uint8_t _expectChunkHash[32]{};

  uint8_t *_chunkBuf = nullptr;
  uint16_t _chunkBufCap = 0;

  void *_fileSha = nullptr;   // mbedtls_sha256_context*
  void *_chunkSha = nullptr;
  bool _fileShaActive = false;
  bool _chunkShaActive = false;
  File _tmpFile;
  bool _tmpOpen = false;

  void notifyControl(const uint8_t *pkt, size_t len);
  void sendHelloAck(uint8_t status);
  void sendBeginAck(uint8_t status);
  void sendChunkAck(uint32_t index, uint8_t status);
  void sendEndAck(uint8_t status, const uint8_t hash[32]);
  void sendError(uint8_t code, const char *msg);

  void handleHello(const uint8_t *data, size_t len);
  void handleBegin(const uint8_t *data, size_t len);
  void handleChunkMeta(const uint8_t *data, size_t len);
  void handleEnd();
  void handleAbort();

  bool ensureChunkBuffer(uint16_t need);
  bool openTempFile();
  void closeTempFile(bool removeFile);
  bool finalizeFile();
  void cleanupSession(bool removeTemp);
  void fail(const char *msg);

  static bool nameOk(const char *name, size_t len);
};
