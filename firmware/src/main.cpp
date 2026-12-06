// Lepro bulb bridge: ESP32 <-Bluetooth-> Lepro light, with a local web page,
// remote control over MQTT and on-device schedules.
#include <Arduino.h>
#include <ArduinoOTA.h>
#include <ESPmDNS.h>
#include <WiFi.h>
#include <esp_wifi.h>
#include <soc/soc_caps.h>

#include "api.h"
#include "app_config.h"
#include "light.h"
#include "diag.h"
#include "log.h"
#include "mqtt_link.h"
#include "scheduler.h"
#include "web.h"

#if SOC_WIFI_SUPPORT_5G
// Dual-band chip (ESP32-C5): joins the router on 2.4 GHz or 5 GHz.
#define WIFI_BANDS_TEXT "2.4 GHz and 5 GHz"
#else
#define WIFI_BANDS_TEXT "2.4 GHz only"
#endif

static bool gNetworkStarted = false;
static uint32_t gWifiLostMs = 0;
static String gSerialLine;

static void startNetworkServices() {
  LOG("Wi-Fi connected: %s (%s, channel %d)  ->  http://%s.local  or  http://%s",
      WiFi.SSID().c_str(), WiFi.channel() > 14 ? "5 GHz" : "2.4 GHz", (int)WiFi.channel(),
      DEVICE_NAME, WiFi.localIP().toString().c_str());
  ArduinoOTA.setHostname(DEVICE_NAME);
  if (strlen(OTA_PASSWORD)) ArduinoOTA.setPassword(OTA_PASSWORD);
  ArduinoOTA.onStart([] { LOG("OTA update starting"); });
  ArduinoOTA.onError([](ota_error_t e) { LOG("OTA error %u", e); });
  ArduinoOTA.begin();  // also starts mDNS with DEVICE_NAME
  MDNS.addService("http", "tcp", 80);
}

static void maintainWifi() {
  if (WiFi.status() == WL_CONNECTED) {
    gWifiLostMs = 0;
    if (!gNetworkStarted) {
      gNetworkStarted = true;
      startNetworkServices();
    }
    return;
  }
  if (gWifiLostMs == 0) {
    gWifiLostMs = millis();
    if (gNetworkStarted) LOG("Wi-Fi lost, reconnecting...");
  }
  // Never connected since boot: once, list the networks the ESP32 can see.
  // Most ESP32s only have a 2.4 GHz radio, so a 5 GHz-only network is missing
  // here; the ESP32-C5 sees both bands.
  static bool scanned = false;
  if (!gNetworkStarted && !scanned && millis() - gWifiLostMs > 20000) {
    scanned = true;
    WiFi.disconnect();
    delay(100);
    int n = WiFi.scanNetworks();
    if (n < 0) {
      LOG("Wi-Fi scan failed");
    } else {
      bool found = false;
      LOG("Wi-Fi networks this ESP32 can see (it sees " WIFI_BANDS_TEXT "):");
      for (int i = 0; i < n; i++) {
        if (i < 20) {
          LOG("  \"%s\"  %d dBm  %s", WiFi.SSID(i).c_str(), WiFi.RSSI(i),
              WiFi.channel(i) > 14 ? "5 GHz" : "2.4 GHz");
        }
        if (WiFi.SSID(i) == WIFI_SSID) found = true;
      }
      if (found) {
        LOG("\"%s\" is in the list, so the Wi-Fi password is probably wrong", WIFI_SSID);
      } else {
#if SOC_WIFI_SUPPORT_5G
        LOG("\"%s\" is NOT in the list: check the name (capitals and spaces count), "
            "that it isn't a hidden network, and move the ESP32 closer to the router.", WIFI_SSID);
#else
        LOG("\"%s\" is NOT in the list: your router isn't broadcasting it on 2.4 GHz "
            "(or the ESP32 is out of range). Turn on the router's 2.4 GHz band, "
            "or use an ESP32-C5, which also joins 5 GHz networks.", WIFI_SSID);
#endif
      }
      WiFi.scanDelete();
    }
    WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  }
  static uint32_t lastHintMs = 0;
  if (millis() - gWifiLostMs > 30000 && millis() - lastHintMs > 30000) {
    lastHintMs = millis();
    LOG("Still not connected to Wi-Fi \"%s\" - check WIFI_SSID / WIFI_PASSWORD (" WIFI_BANDS_TEXT ")",
        WIFI_SSID);
  }
  // Schedules keep running offline; only reboot after a long outage.
  if (millis() - gWifiLostMs > 10UL * 60UL * 1000UL) {
    LOG("Wi-Fi down for 10 minutes - restarting");
    delay(200);
    ESP.restart();
  }
}

static void printHelp() {
  Serial.println(F(
      "Commands:\n"
      "  status                  bridge + light status\n"
      "  on | off | toggle       switch the light\n"
      "  bri <1-100>             brightness in %\n"
      "  ct <kelvin>             white colour temperature (e.g. 2700)\n"
      "  rgb <r> <g> <b>         colour\n"
      "  fade <bri> <seconds>    fade to a brightness\n"
      "  scan                    look for Bluetooth devices\n"
      "  pair <address>          pair with a bulb in pairing mode\n"
      "  forget                  forget the paired bulb\n"
      "  reconnect | refresh     reconnect / read the bulb state\n"
      "  diag [address]          print a device's Bluetooth services\n"
      "  import <json>           load keys exported by lepro-local\n"
      "  sched                   print schedules\n"
      "  sched <json>            replace schedules\n"
      "  log                     print recent log\n"
      "  reboot"));
}

static void runCommandJson(const String& json) {
  String err;
  if (!api::command(json.c_str(), "serial", err)) Serial.printf("error: %s\n", err.c_str());
}

static void runActionJson(const String& json) {
  String err;
  if (!api::action(json.c_str(), err)) Serial.printf("error: %s\n", err.c_str());
}

static void handleSerialLine(String line) {
  line.trim();
  if (line.length() == 0) return;
  int sp = line.indexOf(' ');
  String cmd = sp < 0 ? line : line.substring(0, sp);
  String arg = sp < 0 ? String() : line.substring(sp + 1);
  arg.trim();
  cmd.toLowerCase();

  if (cmd == "help" || cmd == "?") {
    printHelp();
  } else if (cmd == "status") {
    Serial.println(api::stateJson());
    Serial.println(api::infoJson());
  } else if (cmd == "on" || cmd == "off" || cmd == "toggle") {
    String s = cmd;
    s.toUpperCase();
    runCommandJson("{\"state\":\"" + s + "\"}");
  } else if (cmd == "bri") {
    runCommandJson("{\"brightness\":" + String(arg.toInt()) + "}");
  } else if (cmd == "ct") {
    runCommandJson("{\"color_temp\":" + String(arg.toInt()) + "}");
  } else if (cmd == "rgb") {
    int r = 0, g = 0, b = 0;
    sscanf(arg.c_str(), "%d %d %d", &r, &g, &b);
    runCommandJson("{\"color\":{\"r\":" + String(r) + ",\"g\":" + String(g) + ",\"b\":" + String(b) + "}}");
  } else if (cmd == "fade") {
    int bri = 0, secs = 0;
    sscanf(arg.c_str(), "%d %d", &bri, &secs);
    runCommandJson("{\"brightness\":" + String(bri) + ",\"transition\":" + String(secs) + "}");
  } else if (cmd == "scan" || cmd == "forget" || cmd == "reconnect" || cmd == "refresh" ||
             cmd == "reboot") {
    runActionJson("{\"action\":\"" + cmd + "\"}");
  } else if (cmd == "pair") {
    runActionJson("{\"action\":\"pair\",\"address\":\"" + arg + "\"}");
  } else if (cmd == "diag") {
    runActionJson("{\"action\":\"diagnose\",\"address\":\"" + arg + "\"}");
  } else if (cmd == "import") {
    String err;
    if (!light.requestImport(arg, err)) Serial.printf("error: %s\n", err.c_str());
  } else if (cmd == "sched") {
    if (arg.length()) {
      String err;
      if (!scheduler.fromJson(arg, err)) Serial.printf("error: %s\n", err.c_str());
    }
    Serial.println(scheduler.toJson());
    Serial.printf("next: %s\n", scheduler.nextEventText().c_str());
  } else if (cmd == "log") {
    Serial.print(logDump());
  } else {
    Serial.println("unknown command - type help");
  }
}

static void pollSerial() {
  while (Serial.available()) {
    char c = (char)Serial.read();
    if (c == '\n' || c == '\r') {
      if (gSerialLine.length()) handleSerialLine(gSerialLine);
      gSerialLine = "";
    } else if (gSerialLine.length() < 600) {
      gSerialLine += c;
    }
  }
}

void setup() {
  Serial.begin(115200);
  delay(300);
  diagBegin();
  LOG("Lepro bridge %s starting (type help for commands), last restart: %s", FW_VERSION,
      diagResetReason());

  WiFi.setHostname(DEVICE_NAME);  // must be set before the Wi-Fi starts
  WiFi.mode(WIFI_STA);
#if SOC_WIFI_SUPPORT_5G
  // Use whichever band the router offers, so no router settings need changing.
  // (The core does this too; being explicit keeps it if that default changes.)
  if (esp_wifi_set_band_mode(WIFI_BAND_MODE_AUTO) != ESP_OK) LOG("could not enable dual-band Wi-Fi");
#endif
  if (strlen(WIFI_COUNTRY) == 2) {
    // Channel list for this country; 802.11d still follows the router's country.
    esp_err_t err = esp_wifi_set_country_code(WIFI_COUNTRY, true);
    if (err != ESP_OK) LOG("WIFI_COUNTRY \"%s\" not accepted (%s)", WIFI_COUNTRY, esp_err_to_name(err));
  }
  WiFi.setAutoReconnect(true);
  if (strlen(WIFI_SSID) == 0 || strcmp(WIFI_SSID, "your-wifi-name") == 0) {
    LOG("Wi-Fi is not configured: copy include/bridge_config.example.h to include/bridge_config.h");
  }
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  configTzTime(TIMEZONE, NTP_SERVER_1, NTP_SERVER_2);

  light.begin();
  scheduler.begin();
  webBegin();
  mqttLink.begin();
}

void loop() {
  uint32_t t = millis();
  maintainWifi();
  diagStep("Wi-Fi", t);
  if (gNetworkStarted) ArduinoOTA.handle();
  t = millis();
  webLoop();
  diagStep("web request", t);
  t = millis();
  mqttLink.loop();
  diagStep("MQTT", t);
  t = millis();
  scheduler.loop();
  diagStep("schedules", t);
  pollSerial();
  diagCheckStacks(light.taskHandle());
  if (api::rebootRequested) {
    LOG("rebooting");
    delay(500);
    ESP.restart();
  }
  delay(2);
}
