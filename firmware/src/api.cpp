#include "api.h"

#include <ArduinoJson.h>
#include <WiFi.h>
#include <time.h>

#include "app_config.h"
#include "diag.h"
#include "light.h"
#include "mqtt_link.h"
#include "scheduler.h"

namespace api {

volatile bool rebootRequested = false;
volatile bool logRequested = false;

static bool parseHexColour(const char* s, uint8_t& r, uint8_t& g, uint8_t& b) {
  if (!s) return false;
  if (*s == '#') s++;
  if (strlen(s) != 6) return false;
  char* end = nullptr;
  unsigned long v = strtoul(s, &end, 16);
  if (*end) return false;
  r = (v >> 16) & 0xff;
  g = (v >> 8) & 0xff;
  b = v & 0xff;
  return true;
}

bool command(const char* json, const char* source, String& err) {
  JsonDocument doc;
  if (deserializeJson(doc, json)) {
    err = "invalid JSON";
    return false;
  }
  LightCommand c;
  c.source = source;
  bool any = false;

  JsonVariantConst state = doc["state"];
  if (state.is<const char*>()) {
    String s = state.as<const char*>();
    s.toUpperCase();
    if (s == "ON") c.power = 1;
    else if (s == "OFF") c.power = 0;
    else if (s == "TOGGLE") c.power = 2;
    else {
      err = "state must be ON, OFF or TOGGLE";
      return false;
    }
    any = true;
  } else if (state.is<bool>()) {
    c.power = state.as<bool>() ? 1 : 0;
    any = true;
  }
  if (doc["brightness"].is<int>()) {
    int b = doc["brightness"].as<int>();
    c.brightness = (int16_t)(b < 0 ? 0 : (b > 100 ? 100 : b));
    any = true;
  }
  if (doc["color_temp"].is<int>()) {
    int k = doc["color_temp"].as<int>();
    if (k > 0 && k < 1000) k = 1000000 / k;  // mireds -> Kelvin
    if (k > 0) {
      c.kelvin = k;
      any = true;
    }
  }
  JsonVariantConst colour = doc["color"];
  if (colour.is<JsonObjectConst>()) {
    c.r = colour["r"] | 0;
    c.g = colour["g"] | 0;
    c.b = colour["b"] | 0;
    c.hasColour = true;
    any = true;
  } else if (colour.is<const char*>() || doc["hex"].is<const char*>()) {
    const char* hex = colour.is<const char*>() ? colour.as<const char*>() : doc["hex"].as<const char*>();
    if (!parseHexColour(hex, c.r, c.g, c.b)) {
      err = "colour must be #rrggbb";
      return false;
    }
    c.hasColour = true;
    any = true;
  }
  const char* mode = doc["mode"] | "";
  if (strcmp(mode, "white") == 0) {
    c.white = true;
    any = true;
  }
  float transition = doc["transition"] | 0.0f;
  if (transition > 0) c.transitionMs = (uint32_t)(transition * 1000.0f);

  if (!any) {
    err = "nothing to do (use state, brightness, color_temp or color)";
    return false;
  }
  light.apply(c);
  return true;
}

bool action(const char* json, String& err) {
  JsonDocument doc;
  if (deserializeJson(doc, json)) {
    err = "invalid JSON";
    return false;
  }
  String a = (const char*)(doc["action"] | "");
  a.toLowerCase();
  String address = (const char*)(doc["address"] | "");
  if (a == "scan") {
    light.requestScan();
  } else if (a == "pair") {
    if (address.length() == 0) {
      err = "pair needs an address";
      return false;
    }
    light.requestPair(address);
  } else if (a == "forget") {
    light.requestForget();
  } else if (a == "reconnect") {
    light.requestReconnect();
  } else if (a == "refresh") {
    light.requestRefresh();
  } else if (a == "diagnose") {
    light.requestDiagnose(address);
  } else if (a == "import") {
    String data;
    if (doc["data"].is<const char*>()) {
      data = doc["data"].as<const char*>();
    } else {
      serializeJson(doc["data"], data);
    }
    if (!light.requestImport(data, err)) return false;
  } else if (a == "reboot") {
    rebootRequested = true;
  } else if (a == "log") {
    logRequested = true;
  } else {
    err = "unknown action";
    return false;
  }
  return true;
}

String stateJson() {
  LightStatus st = light.status();
  JsonDocument doc;
  doc["state"] = st.state.on ? "ON" : "OFF";
  doc["brightness"] = st.state.brightness;
  doc["color_mode"] = st.state.mode == LightMode::Colour ? "rgb" : "color_temp";
  doc["color_temp"] = st.state.kelvin;
  JsonObject c = doc["color"].to<JsonObject>();
  c["r"] = st.state.r;
  c["g"] = st.state.g;
  c["b"] = st.state.b;
  doc["pending"] = st.pending;
  doc["fading"] = st.fading;
  doc["paired"] = st.paired;
  doc["link"] = linkStateText(st.link);
  doc["error"] = st.error;
  doc["message"] = st.message;
  String out;
  serializeJson(doc, out);
  return out;
}

String infoJson() {
  LightStatus st = light.status();
  JsonDocument doc;
  doc["version"] = FW_VERSION;
  doc["name"] = DEVICE_NAME;
  doc["paired"] = st.paired;
  JsonObject bulb = doc["bulb"].to<JsonObject>();
  bulb["address"] = st.bulbAddress;
  bulb["name"] = st.bulbName;
  bulb["rssi"] = st.rssi;
  bulb["mtu"] = st.mtu;
  bulb["provisioning"] = st.provisioning;
  if (st.lastOkMs) bulb["last_ok_s"] = (millis() - st.lastOkMs) / 1000;
  doc["link"] = linkStateText(st.link);
  doc["error"] = st.error;
  doc["message"] = st.message;
  JsonObject wifi = doc["wifi"].to<JsonObject>();
  wifi["ssid"] = WiFi.SSID();
  wifi["rssi"] = WiFi.RSSI();
  wifi["ip"] = WiFi.localIP().toString();
  if (WiFi.status() == WL_CONNECTED) wifi["band"] = WiFi.channel() > 14 ? "5 GHz" : "2.4 GHz";
  doc["mqtt"] = mqttLink.connected();
  doc["mqtt_enabled"] = (bool)MQTT_ENABLED;
  doc["base_topic"] = MQTT_BASE_TOPIC;
  doc["time_valid"] = scheduler.timeValid();
  if (scheduler.timeValid()) {
    time_t now = time(nullptr);
    struct tm lt;
    localtime_r(&now, &lt);
    char buf[32];
    strftime(buf, sizeof(buf), "%a %d %b %H:%M", &lt);
    doc["time"] = buf;
  }
  doc["tz"] = TIMEZONE;
  doc["ct_min"] = CT_MIN_KELVIN;
  doc["ct_max"] = CT_MAX_KELVIN;
  doc["next"] = scheduler.nextEventText();
  doc["uptime"] = millis() / 1000;
  doc["heap"] = ESP.getFreeHeap();
  doc["heap_min"] = ESP.getMinFreeHeap();
  doc["heap_block"] = ESP.getMaxAllocHeap();
  doc["restart_reason"] = diagResetReason();
  doc["restart_unexpected"] = diagUnexpectedReset();
  JsonArray scan = doc["scan"].to<JsonArray>();
  std::vector<ScanEntry> found = light.scanResults();
  for (size_t i = 0; i < found.size() && i < 15; i++) {
    JsonObject e = scan.add<JsonObject>();
    e["address"] = found[i].address;
    e["name"] = found[i].name;
    e["rssi"] = found[i].rssi;
    e["lepro"] = found[i].lepro;
  }
  String out;
  serializeJson(doc, out);
  return out;
}

}  // namespace api
