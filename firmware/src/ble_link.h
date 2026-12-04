// NimBLE implementation of lepro::Transport plus scanning helpers.
// Only ever used from the light controller task.
#pragma once

#include <Arduino.h>
#include <NimBLEDevice.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>

#include <string>
#include <vector>

#include "lepro_session.h"

struct ScanEntry {
  std::string address;  // "aa:bb:cc:dd:ee:ff"
  uint8_t addrType = 0;
  std::string name;
  int rssi = 0;
  bool lepro = false;  // looks like a Lepro light
};

class BleLink : public lepro::Transport {
 public:
  void begin(const char* deviceName);

  std::vector<ScanEntry> scan(uint32_t seconds);
  bool connect(const std::string& address, uint8_t addrType, std::string& err);
  void disconnect();
  bool isConnected();
  int rssi();
  uint16_t mtu();
  // Lists services / characteristics of the connected device (diagnostics).
  void dumpGatt(const std::string& address, uint8_t addrType);

  // lepro::Transport
  bool write(const uint8_t* data, size_t len) override;
  bool receive(lepro::Bytes& out, uint32_t timeoutMs) override;
  void sleepMs(uint32_t ms) override;
  uint32_t nowMs() override;
  size_t maxWriteLen() override;
  uint32_t unixTime() override;
  uint32_t random32() override;

 private:
  struct RxItem {
    uint16_t len;
    uint8_t data[250];
  };
  void onNotify(const uint8_t* data, size_t len);
  void flushRx();

  NimBLEClient* client_ = nullptr;
  NimBLERemoteCharacteristic* cmd_ = nullptr;
  NimBLERemoteCharacteristic* rsp_ = nullptr;
  QueueHandle_t rxQueue_ = nullptr;
  bool writeNoResponse_ = true;
};
