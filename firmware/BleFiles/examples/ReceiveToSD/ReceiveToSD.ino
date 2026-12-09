/*
 * BleFiles — приём на SD-карту (SPI).
 * Подправь пины CS под свою плату.
 */

#include <SD.h>
#include <SPI.h>
#include <BleFiles.h>

#ifndef SD_CS
#define SD_CS 5
#endif

BleFilesReceiver bleFiles;

void onComplete(const char *name, const char *path) {
  Serial.printf("OK: %s → %s\n", name, path);
}

void setup() {
  Serial.begin(115200);
  delay(300);

  if (!SD.begin(SD_CS)) {
    Serial.println("SD mount failed");
    return;
  }

  bleFiles.setFileSystem(SD);
  bleFiles.onComplete(onComplete);

  BleFilesConfig cfg;
  cfg.deviceName = "BleFiles-ESP";
  cfg.inboxDir = "/inbox";
  cfg.maxFileSize = 8 * 1024 * 1024;
  cfg.maxChunkSize = 4096;

  if (!bleFiles.begin(cfg)) {
    Serial.println("BLE begin failed");
    return;
  }
  Serial.println("Advertising as BleFiles-ESP");
}

void loop() {
  bleFiles.loop();
}
