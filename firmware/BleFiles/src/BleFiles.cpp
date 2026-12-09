#include "BleFiles.h"

#include <BLE2902.h>
#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLEUtils.h>
#include <mbedtls/sha256.h>

#include <cstring>
#include <new>

namespace {

BleFilesReceiver *g_self = nullptr;

static void readChar(BLECharacteristic *c, const uint8_t *&data, size_t &len) {
  data = c->getData();
  len = c->getLength();
}

class ControlCallbacks : public BLECharacteristicCallbacks {
  void onWrite(BLECharacteristic *c) override {
    if (!g_self) return;
    const uint8_t *data = nullptr;
    size_t len = 0;
    readChar(c, data, len);
    if (data && len) g_self->_onControlWrite(data, len);
  }
};

class DataCallbacks : public BLECharacteristicCallbacks {
  void onWrite(BLECharacteristic *c) override {
    if (!g_self) return;
    const uint8_t *data = nullptr;
    size_t len = 0;
    readChar(c, data, len);
    if (data && len) g_self->_onDataWrite(data, len);
  }
};

class ServerCallbacks : public BLEServerCallbacks {
  void onConnect(BLEServer *s) override {
    if (!g_self) return;
    g_self->_onConnect(s->getConnId());
  }
  void onDisconnect(BLEServer *s) override {
    (void)s;
    if (!g_self) return;
    g_self->_onDisconnect();
  }
};

}  // namespace

BleFilesReceiver::~BleFilesReceiver() { end(); }

bool BleFilesReceiver::begin(const char *deviceName) {
  BleFilesConfig cfg = _cfg;
  cfg.deviceName = deviceName;
  return begin(cfg);
}

bool BleFilesReceiver::begin(const BleFilesConfig &cfg) {
  if (_started) return true;
  if (!_fs) {
    fail("setFileSystem() before begin()");
    return false;
  }

  _cfg = cfg;
  if (_cfg.maxChunkSize < 64) _cfg.maxChunkSize = 64;
  if (_cfg.maxChunkSize > 8192) _cfg.maxChunkSize = 8192;

  if (!ensureChunkBuffer(_cfg.maxChunkSize)) {
    fail("chunk buffer alloc failed");
    return false;
  }

  g_self = this;
  _mtuPayload = 180;
  _state = State::Idle;

  if (!_fs->exists(_cfg.inboxDir)) {
    _fs->mkdir(_cfg.inboxDir);
  }

  BLEDevice::init(_cfg.deviceName);
  if (_cfg.preferredMtu >= 23) {
    BLEDevice::setMTU(_cfg.preferredMtu);
  }

  BLEServer *server = BLEDevice::createServer();
  server->setCallbacks(new ServerCallbacks());
  _server = server;

  BLEService *service = server->createService(BLEFILES_SERVICE_UUID);

  BLECharacteristic *control = service->createCharacteristic(
      BLEFILES_CONTROL_UUID,
      BLECharacteristic::PROPERTY_WRITE | BLECharacteristic::PROPERTY_NOTIFY);
  control->addDescriptor(new BLE2902());
  control->setCallbacks(new ControlCallbacks());
  _control = control;

  BLECharacteristic *data = service->createCharacteristic(
      BLEFILES_DATA_UUID,
      BLECharacteristic::PROPERTY_WRITE | BLECharacteristic::PROPERTY_WRITE_NR);
  data->setCallbacks(new DataCallbacks());
  _data = data;

  service->start();

  if (_cfg.startAdvertising) {
    BLEAdvertising *adv = BLEDevice::getAdvertising();
    adv->addServiceUUID(BLEFILES_SERVICE_UUID);
    adv->setScanResponse(true);
    BLEDevice::startAdvertising();
  }

  _started = true;
  return true;
}

void BleFilesReceiver::end() {
  cleanupSession(true);
  if (_chunkBuf) {
    delete[] _chunkBuf;
    _chunkBuf = nullptr;
    _chunkBufCap = 0;
  }
  if (_started) {
    BLEDevice::deinit(true);
    _started = false;
  }
  _server = nullptr;
  _control = nullptr;
  _data = nullptr;
  if (g_self == this) g_self = nullptr;
}

bool BleFilesReceiver::isTransferring() const {
  return _state != State::Idle;
}

void BleFilesReceiver::_onConnect(uint16_t connId) {
  _connId = connId;
  BLEServer *server = static_cast<BLEServer *>(_server);
  if (!server) return;
  uint16_t mtu = server->getPeerMTU(connId);
  if (mtu > 23) {
    _mtuPayload = mtu - 3;
  } else {
    _mtuPayload = 180;
  }
}

void BleFilesReceiver::_onDisconnect() {
  cleanupSession(true);
  BLEDevice::startAdvertising();
}

void BleFilesReceiver::notifyControl(const uint8_t *pkt, size_t len) {
  if (!_control) return;
  auto *c = static_cast<BLECharacteristic *>(_control);
  c->setValue(const_cast<uint8_t *>(pkt), len);
  c->notify();
}

void BleFilesReceiver::sendHelloAck(uint8_t status) {
  uint8_t pkt[9];
  pkt[0] = 0x81;
  pkt[1] = 1;  // protocol version
  pkt[2] = _mtuPayload & 0xff;
  pkt[3] = (_mtuPayload >> 8) & 0xff;
  uint32_t maxf = _cfg.maxFileSize;
  memcpy(pkt + 4, &maxf, 4);
  pkt[8] = status;
  notifyControl(pkt, sizeof(pkt));
}

void BleFilesReceiver::sendBeginAck(uint8_t status) {
  uint8_t pkt[2] = {0x82, status};
  notifyControl(pkt, 2);
}

void BleFilesReceiver::sendChunkAck(uint32_t index, uint8_t status) {
  uint8_t pkt[6];
  pkt[0] = 0x83;
  memcpy(pkt + 1, &index, 4);
  pkt[5] = status;
  notifyControl(pkt, 6);
}

void BleFilesReceiver::sendEndAck(uint8_t status, const uint8_t hash[32]) {
  uint8_t pkt[34];
  pkt[0] = 0x84;
  pkt[1] = status;
  memcpy(pkt + 2, hash, 32);
  notifyControl(pkt, 34);
}

void BleFilesReceiver::sendError(uint8_t code, const char *msg) {
  size_t n = msg ? strnlen(msg, 80) : 0;
  uint8_t pkt[3 + 80];
  pkt[0] = 0x8F;
  pkt[1] = code;
  pkt[2] = static_cast<uint8_t>(n);
  if (n) memcpy(pkt + 3, msg, n);
  notifyControl(pkt, 3 + n);
  if (_onError && msg) _onError(msg);
}

void BleFilesReceiver::_onControlWrite(const uint8_t *data, size_t len) {
  if (!data || len < 1) return;
  switch (data[0]) {
    case 0x01:
      handleHello(data, len);
      break;
    case 0x02:
      handleBegin(data, len);
      break;
    case 0x03:
      handleChunkMeta(data, len);
      break;
    case 0x04:
      handleEnd();
      break;
    case 0x05:
      handleAbort();
      break;
    default:
      sendError(1, "unknown type");
      break;
  }
}

void BleFilesReceiver::handleHello(const uint8_t *data, size_t len) {
  (void)data;
  (void)len;
  // Refresh MTU if peer already negotiated
  if (_server && _connId) {
    uint16_t mtu = static_cast<BLEServer *>(_server)->getPeerMTU(_connId);
    if (mtu > 23) _mtuPayload = mtu - 3;
  }
  sendHelloAck(0);
}

void BleFilesReceiver::handleBegin(const uint8_t *data, size_t len) {
  if (_state != State::Idle) {
    sendBeginAck(4);  // busy
    return;
  }
  if (len < 44) {
    sendBeginAck(3);
    return;
  }

  uint32_t fileSize;
  uint16_t chunkSize;
  uint32_t chunkCount;
  memcpy(&fileSize, data + 1, 4);
  memcpy(&chunkSize, data + 5, 2);
  memcpy(&chunkCount, data + 7, 4);
  memcpy(_expectFileHash, data + 11, 32);
  uint8_t nameLen = data[43];

  if (nameLen == 0 || nameLen > BLEFILES_MAX_NAME || len < 44u + nameLen) {
    sendBeginAck(3);
    return;
  }
  if (!nameOk(reinterpret_cast<const char *>(data + 44), nameLen)) {
    sendBeginAck(3);
    return;
  }
  if (fileSize > _cfg.maxFileSize) {
    sendBeginAck(1);
    return;
  }
  if (chunkSize == 0 || chunkSize > _cfg.maxChunkSize) {
    sendBeginAck(1);
    return;
  }
  if (!ensureChunkBuffer(chunkSize)) {
    sendBeginAck(2);
    return;
  }

  memcpy(_fileName, data + 44, nameLen);
  _fileName[nameLen] = '\0';
  _fileSize = fileSize;
  _chunkSize = chunkSize;
  _chunkCount = chunkCount;
  _expectedIndex = 0;

  snprintf(_tmpPath, sizeof(_tmpPath), "%s/.%s.part", _cfg.inboxDir, _fileName);
  snprintf(_finalPath, sizeof(_finalPath), "%s/%s", _cfg.inboxDir, _fileName);

  if (!openTempFile()) {
    sendBeginAck(2);
    return;
  }

  auto *ctx = new mbedtls_sha256_context();
  mbedtls_sha256_init(ctx);
  mbedtls_sha256_starts(ctx, 0);
  _fileSha = ctx;
  _fileShaActive = true;
  _state = State::Transfer;
  sendBeginAck(0);
}

void BleFilesReceiver::handleChunkMeta(const uint8_t *data, size_t len) {
  if (_state != State::Transfer) {
    sendError(2, "not in transfer");
    return;
  }
  if (len < 39) {
    sendError(2, "short CHUNK_META");
    return;
  }

  uint32_t index;
  uint16_t length;
  memcpy(&index, data + 1, 4);
  memcpy(&length, data + 5, 2);
  if (index != _expectedIndex) {
    sendChunkAck(index, 2);
    return;
  }
  if (length > _chunkBufCap) {
    sendChunkAck(index, 3);
    return;
  }

  _currentIndex = index;
  _chunkLen = length;
  _bytesInChunk = 0;
  memcpy(_expectChunkHash, data + 7, 32);

  if (_chunkShaActive && _chunkSha) {
    mbedtls_sha256_free(static_cast<mbedtls_sha256_context *>(_chunkSha));
    delete static_cast<mbedtls_sha256_context *>(_chunkSha);
  }
  auto *ctx = new mbedtls_sha256_context();
  mbedtls_sha256_init(ctx);
  mbedtls_sha256_starts(ctx, 0);
  _chunkSha = ctx;
  _chunkShaActive = true;
  _state = State::Chunk;
}

void BleFilesReceiver::_onDataWrite(const uint8_t *data, size_t len) {
  if (_state != State::Chunk || !data || len == 0) return;

  if (_bytesInChunk + len > _chunkLen) {
    sendChunkAck(_currentIndex, 3);
    cleanupSession(true);
    return;
  }

  memcpy(_chunkBuf + _bytesInChunk, data, len);
  mbedtls_sha256_update(static_cast<mbedtls_sha256_context *>(_chunkSha), data, len);
  _bytesInChunk += len;

  if (_bytesInChunk < _chunkLen) return;

  uint8_t digest[32];
  mbedtls_sha256_finish(static_cast<mbedtls_sha256_context *>(_chunkSha), digest);
  mbedtls_sha256_free(static_cast<mbedtls_sha256_context *>(_chunkSha));
  delete static_cast<mbedtls_sha256_context *>(_chunkSha);
  _chunkSha = nullptr;
  _chunkShaActive = false;

  if (memcmp(digest, _expectChunkHash, 32) != 0) {
    _state = State::Transfer;
    sendChunkAck(_currentIndex, 1);
    return;
  }

  if (!_tmpOpen || _tmpFile.write(_chunkBuf, _chunkLen) != _chunkLen) {
    sendChunkAck(_currentIndex, 3);
    cleanupSession(true);
    return;
  }

  mbedtls_sha256_update(static_cast<mbedtls_sha256_context *>(_fileSha), _chunkBuf, _chunkLen);
  _expectedIndex++;
  _state = State::Transfer;
  sendChunkAck(_currentIndex, 0);
}

void BleFilesReceiver::handleEnd() {
  if (_state != State::Transfer) {
    sendError(2, "END in bad state");
    return;
  }

  uint8_t digest[32]{};
  if (_fileShaActive && _fileSha) {
    mbedtls_sha256_finish(static_cast<mbedtls_sha256_context *>(_fileSha), digest);
    mbedtls_sha256_free(static_cast<mbedtls_sha256_context *>(_fileSha));
    delete static_cast<mbedtls_sha256_context *>(_fileSha);
    _fileSha = nullptr;
    _fileShaActive = false;
  }

  uint8_t status = 0;
  if (_expectedIndex != _chunkCount) status = 2;
  else if (memcmp(digest, _expectFileHash, 32) != 0) status = 1;

  if (status == 0) {
    if (!finalizeFile()) status = 2;
  } else {
    closeTempFile(true);
  }

  sendEndAck(status, digest);

  if (status == 0 && _onComplete) {
    _onComplete(_fileName, _finalPath);
  } else if (status != 0 && _onError) {
    _onError(status == 1 ? "file hash mismatch" : "incomplete transfer");
  }

  _state = State::Idle;
  _fileName[0] = '\0';
}

void BleFilesReceiver::handleAbort() { cleanupSession(true); }

bool BleFilesReceiver::ensureChunkBuffer(uint16_t need) {
  if (_chunkBuf && _chunkBufCap >= need) return true;
  delete[] _chunkBuf;
  _chunkBuf = new (std::nothrow) uint8_t[need];
  if (!_chunkBuf) {
    _chunkBufCap = 0;
    return false;
  }
  _chunkBufCap = need;
  return true;
}

bool BleFilesReceiver::openTempFile() {
  closeTempFile(true);
  _tmpFile = _fs->open(_tmpPath, FILE_WRITE);
  if (!_tmpFile) return false;
  _tmpOpen = true;
  return true;
}

void BleFilesReceiver::closeTempFile(bool removeFile) {
  if (_tmpOpen) {
    _tmpFile.close();
    _tmpOpen = false;
  }
  if (removeFile && _tmpPath[0] && _fs && _fs->exists(_tmpPath)) {
    _fs->remove(_tmpPath);
  }
}

bool BleFilesReceiver::finalizeFile() {
  if (_tmpOpen) {
    _tmpFile.close();
    _tmpOpen = false;
  }
  if (_fs->exists(_finalPath)) {
    _fs->remove(_finalPath);
  }
  if (!_fs->rename(_tmpPath, _finalPath)) {
    // Some FS impls need copy fallback
    File src = _fs->open(_tmpPath, FILE_READ);
    File dst = _fs->open(_finalPath, FILE_WRITE);
    if (!src || !dst) {
      if (src) src.close();
      if (dst) dst.close();
      closeTempFile(true);
      return false;
    }
    uint8_t buf[512];
    while (true) {
      int n = src.read(buf, sizeof(buf));
      if (n <= 0) break;
      if (dst.write(buf, n) != (size_t)n) {
        src.close();
        dst.close();
        closeTempFile(true);
        _fs->remove(_finalPath);
        return false;
      }
    }
    src.close();
    dst.close();
    _fs->remove(_tmpPath);
  }
  return true;
}

void BleFilesReceiver::cleanupSession(bool removeTemp) {
  if (_chunkShaActive && _chunkSha) {
    mbedtls_sha256_free(static_cast<mbedtls_sha256_context *>(_chunkSha));
    delete static_cast<mbedtls_sha256_context *>(_chunkSha);
    _chunkSha = nullptr;
    _chunkShaActive = false;
  }
  if (_fileShaActive && _fileSha) {
    mbedtls_sha256_free(static_cast<mbedtls_sha256_context *>(_fileSha));
    delete static_cast<mbedtls_sha256_context *>(_fileSha);
    _fileSha = nullptr;
    _fileShaActive = false;
  }
  closeTempFile(removeTemp);
  _state = State::Idle;
  _expectedIndex = 0;
  _bytesInChunk = 0;
  _chunkLen = 0;
}

void BleFilesReceiver::fail(const char *msg) {
  if (_onError) _onError(msg);
}

bool BleFilesReceiver::nameOk(const char *name, size_t len) {
  if (!name || len == 0) return false;
  for (size_t i = 0; i < len; ++i) {
    char c = name[i];
    if (c == '/' || c == '\\' || c == '\0') return false;
  }
  return true;
}
