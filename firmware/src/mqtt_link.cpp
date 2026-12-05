#include "mqtt_link.h"

#include <ArduinoJson.h>
#include <WiFi.h>

#include "api.h"
#include "app_config.h"
#include "light.h"
#include "log.h"
#include "scheduler.h"

MqttLink mqttLink;

void MqttLink::begin() {
  if (!MQTT_ENABLED) {
    LOG("MQTT disabled - local web page only");
    return;
  }
  base_ = MQTT_BASE_TOPIC;
  while (base_.endsWith("/")) base_.remove(base_.length() - 1);
  char id[40];
  snprintf(id, sizeof(id), "%s-%06lx", DEVICE_NAME, (unsigned long)(ESP.getEfuseMac() & 0xffffff));
  clientId_ = id;

#if MQTT_TLS
#if MQTT_TLS_INSECURE
  tls_.setInsecure();
#elif defined(MQTT_CA_CERT)
  tls_.setCACert(MQTT_CA_CERT);
#else
  // Trust the same public certificate authorities as a web browser (Mozilla's
  // list, built into the ESP32 core), so any cloud broker with a normal
  // certificate works (EMQX, HiveMQ, ...) without pasting certificates.
  tls_.useBuiltinCACertBundle();
#endif
  // The defaults (30 s to connect, 120 s for the TLS handshake) could freeze
  // the web page for minutes when the network or memory is short.
  tls_.setConnectionTimeout(8000);
  tls_.setHandshakeTimeout(12);
  client_.setClient(tls_);
#else
  plain_.setConnectionTimeout(8000);
  client_.setClient(plain_);
#endif
  client_.setServer(MQTT_HOST, MQTT_PORT);
  client_.setBufferSize(6144);  // internal RAM is tight while Bluetooth is busy
  client_.setKeepAlive(30);
  client_.setSocketTimeout(10);
  client_.setCallback([this](char* t, uint8_t* p, unsigned int n) { onMessage(t, p, n); });
}

bool MqttLink::connected() { return MQTT_ENABLED && client_.connected(); }

void MqttLink::publish(const char* suffix, const String& payload, bool retained) {
  String topic = base_ + suffix;
  if (!client_.publish(topic.c_str(), (const uint8_t*)payload.c_str(), payload.length(), retained)) {
    LOG("MQTT publish to %s failed (%u bytes)", topic.c_str(), payload.length());
  }
}

void MqttLink::connect() {
  if (WiFi.status() != WL_CONNECTED) return;
  // TLS certificates can only be checked once the clock is set.
  if (MQTT_TLS && !scheduler.timeValid() && millis() < 30000) return;
  if (retrySoon_) {
    retrySoon_ = false;
    lastAttemptMs_ = 0;
  }
  if (millis() - lastAttemptMs_ < backoffMs_ && lastAttemptMs_ != 0) return;
  lastAttemptMs_ = millis();

  String will = base_ + "/availability";
  LOG("MQTT: connecting to %s:%d ...", MQTT_HOST, MQTT_PORT);
  bool ok = client_.connect(clientId_.c_str(), MQTT_USER, MQTT_PASSWORD, will.c_str(), 1, true,
                            "offline");
  if (!ok) {
    LOG("MQTT: connect failed (state %d) - retrying in %lus", client_.state(),
        (unsigned long)(backoffMs_ / 1000));
#if MQTT_TLS
    char tlsErr[100];
    int tlsCode = tls_.lastError(tlsErr, sizeof(tlsErr));
    needMemory_ = tlsCode == -0x8D || ESP.getMaxAllocHeap() < 40000;  // PSA_ERROR_INSUFFICIENT_MEMORY
    if (tlsCode != 0) {
      LOG("MQTT: TLS error: %s (free memory %u, largest block %u)", tlsErr,
          (unsigned)ESP.getFreeHeap(), (unsigned)ESP.getMaxAllocHeap());
    }
#endif
    backoffMs_ = backoffMs_ * 2 > 60000 ? 60000 : backoffMs_ * 2;
    return;
  }
  backoffMs_ = 5000;
  needMemory_ = false;
  LOG("MQTT: connected as %s", clientId_.c_str());
  publish("/availability", "online", true);
  client_.subscribe((base_ + "/set").c_str(), 1);
  client_.subscribe((base_ + "/action").c_str(), 1);
  client_.subscribe((base_ + "/schedules/set").c_str(), 1);
  if (MQTT_HA_DISCOVERY) publishDiscovery();
  lastLightChange_ = 0xffffffff;  // republish everything
  infoDirty_ = true;
  schedulesDirty_ = true;
}

void MqttLink::onMessage(char* topic, uint8_t* payload, unsigned int len) {
  String t(topic);
  String body;
  body.reserve(len + 1);
  for (unsigned int i = 0; i < len; i++) body += (char)payload[i];

  String err;
  bool ok;
  if (t == base_ + "/set") {
    ok = api::command(body.c_str(), "mqtt", err);
  } else if (t == base_ + "/action") {
    ok = api::action(body.c_str(), err);
  } else if (t == base_ + "/schedules/set") {
    ok = scheduler.fromJson(body, err);
    if (ok) LOG("schedules updated over MQTT");
  } else {
    return;
  }
  JsonDocument doc;
  doc["ok"] = ok;
  if (!ok) doc["error"] = err;
  result_ = "";
  serializeJson(doc, result_);
  if (!ok) LOG("MQTT request rejected: %s", err.c_str());
}

void MqttLink::publishDiscovery() {
  String uid = clientId_;
  uid.replace("-", "_");
  JsonDocument doc;
  doc["name"] = nullptr;  // use the device name
  doc["uniq_id"] = uid;
  doc["schema"] = "json";
  doc["cmd_t"] = base_ + "/set";
  doc["stat_t"] = base_ + "/state";
  doc["avty_t"] = base_ + "/availability";
  doc["brightness"] = true;
  doc["brightness_scale"] = 100;
  doc["color_temp_kelvin"] = true;
  doc["min_kelvin"] = CT_MIN_KELVIN;
  doc["max_kelvin"] = CT_MAX_KELVIN;
  JsonArray modes = doc["supported_color_modes"].to<JsonArray>();
  modes.add("color_temp");
  modes.add("rgb");
  JsonObject dev = doc["dev"].to<JsonObject>();
  dev["ids"].to<JsonArray>().add(uid);
  dev["name"] = "Lepro bulb";
  dev["mf"] = "Lepro";
  dev["mdl"] = "B1 via ESP32 bridge";
  dev["sw"] = FW_VERSION;
  String payload;
  serializeJson(doc, payload);
  String topic = "homeassistant/light/" + uid + "/config";
  client_.publish(topic.c_str(), (const uint8_t*)payload.c_str(), payload.length(), true);
}

void MqttLink::loop() {
  if (!MQTT_ENABLED) return;
  if (!client_.connected()) {
    connect();
    return;
  }
  client_.loop();

  uint32_t now = millis();
  uint32_t lc = light.changeCounter();
  if (lc != lastLightChange_ && now - lastStateMs_ > 250) {
    lastLightChange_ = lc;
    lastStateMs_ = now;
    publish("/state", api::stateJson(), true);
    infoDirty_ = true;
  }
  if (scheduler.changeCounter() != lastSchedChange_) {
    lastSchedChange_ = scheduler.changeCounter();
    schedulesDirty_ = true;
  }
  if (schedulesDirty_) {
    schedulesDirty_ = false;
    publish("/schedules", scheduler.toJson(), true);
    infoDirty_ = true;
  }
  if ((infoDirty_ && now - lastInfoMs_ > 1000) || now - lastInfoMs_ > 60000) {
    infoDirty_ = false;
    lastInfoMs_ = now;
    publish("/info", api::infoJson(), true);
  }
  if (result_.length()) {
    publish("/result", result_, false);
    result_ = "";
  }
  if (api::logRequested) {
    api::logRequested = false;
    String log = logDump();
    if (log.length() > 5500) log = log.substring(log.length() - 5500);
    publish("/log", log, false);
  }
}
