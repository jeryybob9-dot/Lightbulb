// JSON commands and status shared by the web page, MQTT and the serial console.
//
// Light command (POST /api/set, MQTT <base>/set):
//   {"state":"ON"|"OFF"|"TOGGLE", "brightness":0-100, "color_temp":2700-6500,
//    "color":{"r":255,"g":0,"b":0}, "mode":"white", "transition":seconds}
//   Every field is optional.
//
// Bridge action (POST /api/action, MQTT <base>/action):
//   {"action":"scan"}                         look for Bluetooth devices
//   {"action":"pair","address":"aa:bb:.."}    pair with a bulb in pairing mode
//   {"action":"forget"}                       forget the paired bulb
//   {"action":"reconnect"} / {"action":"refresh"}
//   {"action":"diagnose","address":"..."}     log the bulb's GATT table
//   {"action":"import","data":{...}}          keys exported by lepro-local
//   {"action":"reboot"}
#pragma once

#include <Arduino.h>

namespace api {

bool command(const char* json, const char* source, String& err);
bool action(const char* json, String& err);

String stateJson();
String infoJson();

// Set by {"action":"reboot"}; main loop restarts the ESP32.
extern volatile bool rebootRequested;
// Set by {"action":"log"}; MQTT publishes the log once.
extern volatile bool logRequested;

}  // namespace api
