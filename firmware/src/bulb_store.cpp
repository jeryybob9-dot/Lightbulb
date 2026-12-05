#include "bulb_store.h"

#include <ArduinoJson.h>
#include <Preferences.h>

#include "lepro_crypto.h"
#include "lepro_protocol.h"

static const char* kNs = "bulb";

bool bulbStoreLoad(StoredBulb& out) {
  Preferences p;
  if (!p.begin(kNs, true)) return false;
  bool ok = p.getBool("paired", false);
  if (ok) {
    ok = p.getBytes("mac", out.creds.mac, 6) == 6 && p.getBytes("hs", out.creds.hs, 16) == 16 &&
         p.getBytes("a16", out.creds.auth16, 16) == 16 &&
         p.getBytes("a32", out.creds.auth32, 32) == 32 &&
         p.getBytes("cc", out.creds.ctrlC, 16) == 16 && p.getBytes("cd", out.creds.ctrlD, 16) == 16;
    out.addrType = p.getUChar("atype", 0);
    out.name = p.getString("name", "");
  }
  p.end();
  out.paired = ok;
  return ok;
}

bool bulbStoreSave(const StoredBulb& b) {
  Preferences p;
  if (!p.begin(kNs, false)) return false;
  p.putBytes("mac", b.creds.mac, 6);
  p.putBytes("hs", b.creds.hs, 16);
  p.putBytes("a16", b.creds.auth16, 16);
  p.putBytes("a32", b.creds.auth32, 32);
  p.putBytes("cc", b.creds.ctrlC, 16);
  p.putBytes("cd", b.creds.ctrlD, 16);
  p.putUChar("atype", b.addrType);
  p.putString("name", b.name);
  bool ok = p.putBool("paired", true) > 0;
  p.end();
  return ok;
}

void bulbStoreForget() {
  Preferences p;
  if (p.begin(kNs, false)) {
    p.clear();
    p.end();
  }
}

bool bulbStoreParseImport(const char* json, StoredBulb& out, String& err) {
  JsonDocument doc;
  if (deserializeJson(doc, json)) {
    err = "not valid JSON";
    return false;
  }
  const char* mac = doc["mac"];
  if (!mac || !lepro::parseMac(mac, out.creds.mac)) {
    err = "missing or bad \"mac\"";
    return false;
  }
  // Tokens from lepro-local are not needed (the bridge pairs on every
  // connection); only the address is used.
  out.addrType = doc["addr_type"] | 0;
  out.name = (const char*)(doc["name"] | "imported");
  out.paired = true;
  return true;
}
