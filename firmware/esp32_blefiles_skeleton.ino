/*
 * BleFiles Protocol v1 — скелет для ESP32 (Arduino BLE)
 * Полная спецификация: ../PROTOCOL.md
 *
 * Зависимости: ESP32 Arduino core + встроенный BLE.
 * Это каркас: FS/запись файла нужно дописать под SPIFFS/LittleFS/SD.
 */

#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLEUtils.h>
#include <BLE2902.h>
#include <mbedtls/sha256.h>

#define SERVICE_UUID        "bf100000-1a2b-3c4d-5e6f-7a8b9c0d1e2f"
#define CONTROL_UUID        "bf100001-1a2b-3c4d-5e6f-7a8b9c0d1e2f"
#define DATA_UUID           "bf100002-1a2b-3c4d-5e6f-7a8b9c0d1e2f"

#define PROTOCOL_VERSION    1
#define MTU_PAYLOAD_DEFAULT 180
#define MAX_FILE_SIZE       (2 * 1024 * 1024)

enum State { ST_IDLE, ST_TRANSFER, ST_CHUNK };

BLECharacteristic *pControl;
BLECharacteristic *pData;

State state = ST_IDLE;
uint16_t mtuPayload = MTU_PAYLOAD_DEFAULT;

uint32_t fileSize = 0;
uint16_t chunkSize = 0;
uint32_t chunkCount = 0;
uint32_t expectedIndex = 0;
uint8_t  expectFileHash[32];
char     fileName[65];

uint32_t chunkLen = 0;
uint32_t bytesInChunk = 0;
uint8_t  expectChunkHash[32];
uint32_t currentIndex = 0;

mbedtls_sha256_context fileSha;
mbedtls_sha256_context chunkSha;
bool fileShaActive = false;
bool chunkShaActive = false;

// TODO: буфер чанка / файловый дескриптор
// static uint8_t chunkBuf[4096];

static void notifyControl(const uint8_t *data, size_t len) {
  pControl->setValue((uint8_t *)data, len);
  pControl->notify();
}

static void sendHelloAck(uint8_t status) {
  uint8_t pkt[9];
  pkt[0] = 0x81;
  pkt[1] = PROTOCOL_VERSION;
  pkt[2] = mtuPayload & 0xff;
  pkt[3] = (mtuPayload >> 8) & 0xff;
  uint32_t maxf = MAX_FILE_SIZE;
  memcpy(pkt + 4, &maxf, 4);
  pkt[8] = status;
  notifyControl(pkt, sizeof(pkt));
}

static void sendBeginAck(uint8_t status) {
  uint8_t pkt[2] = {0x82, status};
  notifyControl(pkt, 2);
}

static void sendChunkAck(uint32_t index, uint8_t status) {
  uint8_t pkt[6];
  pkt[0] = 0x83;
  memcpy(pkt + 1, &index, 4);
  pkt[5] = status;
  notifyControl(pkt, 6);
}

static void sendEndAck(uint8_t status, const uint8_t hash[32]) {
  uint8_t pkt[34];
  pkt[0] = 0x84;
  pkt[1] = status;
  memcpy(pkt + 2, hash, 32);
  notifyControl(pkt, 34);
}

static void cleanupSession() {
  if (fileShaActive) {
    mbedtls_sha256_free(&fileSha);
    fileShaActive = false;
  }
  if (chunkShaActive) {
    mbedtls_sha256_free(&chunkSha);
    chunkShaActive = false;
  }
  state = ST_IDLE;
  expectedIndex = 0;
  bytesInChunk = 0;
  // TODO: удалить temp-файл
}

class ControlCallbacks : public BLECharacteristicCallbacks {
  void onWrite(BLECharacteristic *c) override {
    std::string v = c->getValue();
    if (v.empty()) return;
    const uint8_t *buf = (const uint8_t *)v.data();
    size_t len = v.size();
    uint8_t type = buf[0];

    if (type == 0x01) { // HELLO
      sendHelloAck(0);
      return;
    }

    if (type == 0x05) { // ABORT
      cleanupSession();
      return;
    }

    if (type == 0x02 && state == ST_IDLE && len >= 44) { // BEGIN
      memcpy(&fileSize, buf + 1, 4);
      memcpy(&chunkSize, buf + 5, 2);
      memcpy(&chunkCount, buf + 7, 4);
      memcpy(expectFileHash, buf + 11, 32);
      uint8_t nameLen = buf[43];
      if (nameLen == 0 || nameLen > 64 || len < 44u + nameLen) {
        sendBeginAck(3);
        return;
      }
      if (fileSize > MAX_FILE_SIZE) {
        sendBeginAck(1);
        return;
      }
      memcpy(fileName, buf + 44, nameLen);
      fileName[nameLen] = 0;

      mbedtls_sha256_init(&fileSha);
      mbedtls_sha256_starts(&fileSha, 0);
      fileShaActive = true;
      expectedIndex = 0;
      state = ST_TRANSFER;
      // TODO: открыть temp файл fileName
      sendBeginAck(0);
      return;
    }

    if (type == 0x03 && state == ST_TRANSFER && len >= 39) { // CHUNK_META
      uint32_t index;
      uint16_t length;
      memcpy(&index, buf + 1, 4);
      memcpy(&length, buf + 5, 2);
      if (index != expectedIndex) {
        sendChunkAck(index, 2);
        return;
      }
      currentIndex = index;
      chunkLen = length;
      bytesInChunk = 0;
      memcpy(expectChunkHash, buf + 7, 32);
      mbedtls_sha256_init(&chunkSha);
      mbedtls_sha256_starts(&chunkSha, 0);
      chunkShaActive = true;
      state = ST_CHUNK;
      return;
    }

    if (type == 0x04 && state == ST_TRANSFER) { // END
      uint8_t digest[32] = {0};
      if (fileShaActive) {
        mbedtls_sha256_finish(&fileSha, digest);
        mbedtls_sha256_free(&fileSha);
        fileShaActive = false;
      }
      uint8_t status = 0;
      if (expectedIndex != chunkCount) status = 2;
      else if (memcmp(digest, expectFileHash, 32) != 0) status = 1;
      // TODO: status==0 → rename temp; else delete
      sendEndAck(status, digest);
      state = ST_IDLE;
      return;
    }
  }
};

class DataCallbacks : public BLECharacteristicCallbacks {
  void onWrite(BLECharacteristic *c) override {
    if (state != ST_CHUNK) return;
    std::string v = c->getValue();
    if (v.empty()) return;

    const uint8_t *data = (const uint8_t *)v.data();
    size_t n = v.size();
    if (bytesInChunk + n > chunkLen) {
      sendChunkAck(currentIndex, 3);
      cleanupSession();
      return;
    }

    mbedtls_sha256_update(&chunkSha, data, n);
    // TODO: писать data в RAM-буфер чанка (не в файл и не в fileSha до проверки хэша)
    bytesInChunk += n;

    if (bytesInChunk == chunkLen) {
      uint8_t digest[32];
      mbedtls_sha256_finish(&chunkSha, digest);
      mbedtls_sha256_free(&chunkSha);
      chunkShaActive = false;

      if (memcmp(digest, expectChunkHash, 32) == 0) {
        // TODO: append chunkBuf[0..chunkLen) в файл
        // mbedtls_sha256_update(&fileSha, chunkBuf, chunkLen);
        expectedIndex++;
        sendChunkAck(currentIndex, 0);
        state = ST_TRANSFER;
      } else {
        // TODO: отбросить chunkBuf
        sendChunkAck(currentIndex, 1);
        state = ST_TRANSFER;
      }
    }
  }
};

class ServerCallbacks : public BLEServerCallbacks {
  void onConnect(BLEServer *s) override {
    // после connect можно уточнить MTU:
    // mtuPayload = s->getPeerMTU(s->getConnId()) - 3;
  }
  void onDisconnect(BLEServer *s) override {
    cleanupSession();
    BLEDevice::startAdvertising();
  }
};

void setup() {
  Serial.begin(115200);
  BLEDevice::init("BleFiles-ESP");
  BLEDevice::setMTU(247);

  BLEServer *server = BLEDevice::createServer();
  server->setCallbacks(new ServerCallbacks());

  BLEService *service = server->createService(SERVICE_UUID);

  pControl = service->createCharacteristic(
      CONTROL_UUID,
      BLECharacteristic::PROPERTY_WRITE | BLECharacteristic::PROPERTY_NOTIFY);
  pControl->addDescriptor(new BLE2902());
  pControl->setCallbacks(new ControlCallbacks());

  pData = service->createCharacteristic(
      DATA_UUID,
      BLECharacteristic::PROPERTY_WRITE | BLECharacteristic::PROPERTY_WRITE_NR);
  pData->setCallbacks(new DataCallbacks());

  service->start();

  BLEAdvertising *adv = BLEDevice::getAdvertising();
  adv->addServiceUUID(SERVICE_UUID);
  adv->setScanResponse(true);
  BLEDevice::startAdvertising();
  Serial.println("BleFiles advertising");
}

void loop() {
  delay(200);
}
