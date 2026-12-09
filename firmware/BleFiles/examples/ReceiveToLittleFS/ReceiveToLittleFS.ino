/*
 * BleFiles — приём файла с телефона (PWA) на ESP32 в LittleFS.
 *
 * 1. Скопируй папку firmware/BleFiles в Arduino/libraries/BleFiles
 *    (или Sketch → Include Library → Add .ZIP Library)
 * 2. Плата: ESP32 Dev Module (Arduino-ESP32 core)
 * 3. Залей этот пример, открой Serial 115200
 * 4. На телефоне открой PWA → Подключить ESP32 → BleFiles-ESP → Отправить
 */

#include <LittleFS.h>
#include <BleFiles.h>

BleFilesReceiver bleFiles;

void onComplete(const char *name, const char *path) {
  File f = LittleFS.open(path, "r");
  size_t sz = f ? f.size() : 0;
  if (f) f.close();
  Serial.printf("OK: %s → %s (%u bytes)\n", name, path, (unsigned)sz);
}

void onError(const char *msg) {
  Serial.printf("ERR: %s\n", msg);
}

void setup() {
  Serial.begin(115200);
  delay(300);
  Serial.println("BleFiles / LittleFS");

  if (!LittleFS.begin(true)) {
    Serial.println("LittleFS mount failed");
    return;
  }

  bleFiles.setFileSystem(LittleFS);
  bleFiles.onComplete(onComplete);
  bleFiles.onError(onError);

  BleFilesConfig cfg;
  cfg.deviceName = "BleFiles-ESP";
  cfg.inboxDir = "/inbox";
  cfg.maxFileSize = 512 * 1024;  // 512 KB — подгони под Flash
  cfg.maxChunkSize = 4096;
  cfg.preferredMtu = 247;

  if (!bleFiles.begin(cfg)) {
    Serial.println("BLE begin failed");
    return;
  }

  Serial.println("Advertising as BleFiles-ESP");
}

void loop() {
  bleFiles.loop();
  delay(50);
}
