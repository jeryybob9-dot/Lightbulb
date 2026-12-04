#include "ble_link.h"

#include <esp_random.h>
#include <algorithm>
#include <time.h>

#include "log.h"
#include "lepro_protocol.h"

static const uint16_t kPreferredMtu = 247;

void BleLink::begin(const char* deviceName) {
  NimBLEDevice::init(deviceName);
  NimBLEDevice::setMTU(kPreferredMtu);
  NimBLEDevice::setPower(ESP_PWR_LVL_P9);
  rxQueue_ = xQueueCreate(24, sizeof(RxItem));
  client_ = NimBLEDevice::createClient();
  client_->setConnectTimeout(10);  // seconds
}

std::vector<ScanEntry> BleLink::scan(uint32_t seconds) {
  std::vector<ScanEntry> out;
  NimBLEScan* s = NimBLEDevice::getScan();
  s->setActiveScan(true);
  s->setInterval(100);
  s->setWindow(90);
  NimBLEScanResults results = s->start(seconds, false);
  NimBLEUUID svc(lepro::SERVICE_UUID);
  for (int i = 0; i < results.getCount(); i++) {
    NimBLEAdvertisedDevice d = results.getDevice(i);
    ScanEntry e;
    e.address = d.getAddress().toString();
    e.addrType = d.getAddress().getType();
    e.name = d.haveName() ? d.getName() : "";
    e.rssi = d.getRSSI();
    std::string upper = e.name;
    for (size_t k = 0; k < upper.size(); k++) upper[k] = (char)toupper((unsigned char)upper[k]);
    e.lepro = d.isAdvertisingService(svc) || upper.rfind("LP", 0) == 0 ||
              upper.find("LEPRO") != std::string::npos;
    out.push_back(e);
  }
  s->clearResults();
  // Lepro-looking devices first, then by signal strength.
  std::sort(out.begin(), out.end(), [](const ScanEntry& a, const ScanEntry& b) {
    if (a.lepro != b.lepro) return a.lepro;
    return a.rssi > b.rssi;
  });
  return out;
}

void BleLink::flushRx() {
  if (rxQueue_) xQueueReset(rxQueue_);
}

void BleLink::onNotify(const uint8_t* data, size_t len) {
  RxItem item;
  if (len > sizeof(item.data)) len = sizeof(item.data);
  item.len = (uint16_t)len;
  memcpy(item.data, data, len);
  xQueueSend(rxQueue_, &item, 0);
}

bool BleLink::connect(const std::string& address, uint8_t addrType, std::string& err) {
  if (client_->isConnected()) client_->disconnect();
  cmd_ = nullptr;
  rsp_ = nullptr;
  flushRx();

  NimBLEAddress addr(address, addrType);
  if (!client_->connect(addr, true)) {
    err = "could not connect (is the bulb powered and within range?)";
    return false;
  }
  NimBLERemoteService* svc = client_->getService(NimBLEUUID(lepro::SERVICE_UUID));
  if (!svc) {
    err = "connected, but the Lepro service was not found (run Diagnose and share the log)";
    client_->disconnect();
    return false;
  }
  cmd_ = svc->getCharacteristic(NimBLEUUID(lepro::CMD_CHAR_UUID));
  rsp_ = svc->getCharacteristic(NimBLEUUID(lepro::RSP_CHAR_UUID));
  if (!cmd_ || !rsp_) {
    err = "Lepro characteristics missing";
    client_->disconnect();
    return false;
  }
  writeNoResponse_ = cmd_->canWriteNoResponse();
  bool subscribed = rsp_->subscribe(
      true,
      [this](NimBLERemoteCharacteristic*, uint8_t* data, size_t len, bool) { onNotify(data, len); },
      true);
  if (!subscribed) {
    err = "could not subscribe to notifications";
    client_->disconnect();
    return false;
  }
  // MTU exchange runs automatically after connecting; give it a moment.
  for (int i = 0; i < 10 && client_->getMTU() < 64; i++) delay(50);
  LOG("BLE connected to %s (MTU %u, rssi %d)", address.c_str(), client_->getMTU(), client_->getRssi());
  if (client_->getMTU() < 61) {
    LOG("warning: MTU %u is small; long commands may fail", client_->getMTU());
  }
  delay(300);
  return true;
}

void BleLink::disconnect() {
  if (client_ && client_->isConnected()) {
    client_->disconnect();
    for (int i = 0; i < 20 && client_->isConnected(); i++) delay(50);
  }
  cmd_ = nullptr;
  rsp_ = nullptr;
}

bool BleLink::isConnected() { return client_ && client_->isConnected() && cmd_ != nullptr; }

int BleLink::rssi() { return isConnected() ? client_->getRssi() : 0; }

uint16_t BleLink::mtu() { return isConnected() ? client_->getMTU() : 0; }

void BleLink::dumpGatt(const std::string& address, uint8_t addrType) {
  if (client_->isConnected()) client_->disconnect();
  LOG("diagnose: connecting to %s (type %u)", address.c_str(), addrType);
  if (!client_->connect(NimBLEAddress(address, addrType), true)) {
    LOG("diagnose: connection failed");
    return;
  }
  LOG("diagnose: MTU %u, rssi %d", client_->getMTU(), client_->getRssi());
  std::vector<NimBLERemoteService*>* services = client_->getServices(true);
  for (size_t i = 0; i < services->size(); i++) {
    NimBLERemoteService* s = (*services)[i];
    LOG("service %s", s->getUUID().toString().c_str());
    std::vector<NimBLERemoteCharacteristic*>* chars = s->getCharacteristics(true);
    for (size_t j = 0; j < chars->size(); j++) {
      NimBLERemoteCharacteristic* c = (*chars)[j];
      LOG("  char %s handle %u%s%s%s%s", c->getUUID().toString().c_str(), c->getHandle(),
          c->canRead() ? " read" : "", c->canWrite() ? " write" : "",
          c->canWriteNoResponse() ? " write-no-rsp" : "", c->canNotify() ? " notify" : "");
    }
  }
  client_->disconnect();
  cmd_ = nullptr;
  rsp_ = nullptr;
}

bool BleLink::write(const uint8_t* data, size_t len) {
  if (!isConnected()) return false;
  bool ok = cmd_->writeValue(data, len, !writeNoResponse_);
  if (!ok) LOG("BLE write of %u bytes failed", (unsigned)len);
  return ok;
}

bool BleLink::receive(lepro::Bytes& out, uint32_t timeoutMs) {
  RxItem item;
  if (xQueueReceive(rxQueue_, &item, pdMS_TO_TICKS(timeoutMs)) != pdTRUE) return false;
  out.assign(item.data, item.data + item.len);
  return true;
}

void BleLink::sleepMs(uint32_t ms) { vTaskDelay(pdMS_TO_TICKS(ms)); }

uint32_t BleLink::nowMs() { return millis(); }

size_t BleLink::maxWriteLen() {
  uint16_t m = mtu();
  return m > 3 ? m - 3 : 20;
}

uint32_t BleLink::unixTime() { return (uint32_t)time(nullptr); }

uint32_t BleLink::random32() { return esp_random(); }
