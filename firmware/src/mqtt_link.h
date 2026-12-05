// Remote access through an MQTT broker (e.g. a free EMQX Serverless deployment).
//
// Topics (prefix MQTT_BASE_TOPIC, e.g. lepro/bulb1):
//   <base>/set            -> light command JSON (see api.h)
//   <base>/action         -> bridge action JSON (see api.h)
//   <base>/schedules/set  -> full schedule list JSON (see scheduler.h)
//   <base>/state          <- light state (retained)
//   <base>/schedules      <- schedule list (retained)
//   <base>/info           <- bridge status (retained)
//   <base>/availability   <- "online" / "offline" (retained, last will)
//   <base>/result         <- {"ok":bool,"error":"..."} for the last request
//   <base>/log            <- recent log lines after {"action":"log"}
#pragma once

#include <Arduino.h>
#include <PubSubClient.h>
#include <WiFiClient.h>
#include <WiFiClientSecure.h>

class MqttLink {
 public:
  void begin();
  void loop();
  bool connected();
  // Set while TLS reconnects fail for lack of memory (safe from any task).
  bool needsMemory() const { return needMemory_; }
  // Try to reconnect at the next loop instead of waiting for the backoff.
  void retrySoon() { retrySoon_ = true; }

 private:
  void connect();
  void onMessage(char* topic, uint8_t* payload, unsigned int len);
  void publish(const char* suffix, const String& payload, bool retained);
  void publishDiscovery();

  WiFiClientSecure tls_;
  WiFiClient plain_;
  PubSubClient client_;
  String base_;
  String clientId_;
  uint32_t lastAttemptMs_ = 0;
  uint32_t backoffMs_ = 5000;
  uint32_t lastLightChange_ = 0xffffffff;
  uint32_t lastSchedChange_ = 0xffffffff;
  uint32_t lastStateMs_ = 0;
  uint32_t lastInfoMs_ = 0;
  bool infoDirty_ = true;
  bool schedulesDirty_ = true;
  String result_;
  volatile bool needMemory_ = false;
  volatile bool retrySoon_ = false;
};

extern MqttLink mqttLink;
