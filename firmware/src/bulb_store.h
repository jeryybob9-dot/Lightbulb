// Persists the paired bulb (address + per-bulb tokens) in flash (NVS).
#pragma once

#include <Arduino.h>

#include "lepro_session.h"

struct StoredBulb {
  bool paired = false;
  lepro::Credentials creds;
  uint8_t addrType = 0;  // BLE address type (0 public, 1 random)
  String name;
};

bool bulbStoreLoad(StoredBulb& out);
bool bulbStoreSave(const StoredBulb& b);
void bulbStoreForget();

// Accepts the JSON written by lepro-local's `lepro-bond`
// ({"mac": "...", "tokens": {"hs", "auth_16", "auth_32", "ctrl_c", "ctrl_d"}}).
bool bulbStoreParseImport(const char* json, StoredBulb& out, String& err);
