#include "lepro_dp.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace lepro {

static int clampInt(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }

std::string buildDpJson(const DpState& st) {
  std::string out = "{";
  char buf[48];
  bool first = true;
  auto addInt = [&](const char* key, int value) {
    snprintf(buf, sizeof(buf), "%s\"%s\":%d", first ? "" : ",", key, value);
    out += buf;
    first = false;
  };
  if (st.power >= 0) addInt("d1", st.power ? 1 : 0);
  if (st.mode >= 0) addInt("d2", st.mode);
  if (st.bright >= 0) addInt("d3", clampInt(st.bright, 10, 1000));
  if (st.temp >= 0) addInt("d4", clampInt(st.temp, 0, 1000));
  if (st.h >= 0 && st.s >= 0 && st.v >= 0) {
    snprintf(buf, sizeof(buf), "%s\"d5\":\"%04X%04X%04X\"", first ? "" : ",",
             clampInt(st.h, 0, 359), clampInt(st.s, 0, 1000), clampInt(st.v, 0, 1000));
    out += buf;
    first = false;
  }
  out += "}";
  return out;
}

// Finds `"key":` and returns a pointer to the first char of the value.
static const char* findValue(const char* json, const char* key) {
  char pattern[16];
  snprintf(pattern, sizeof(pattern), "\"%s\":", key);
  const char* p = strstr(json, pattern);
  if (!p) return nullptr;
  p += strlen(pattern);
  while (*p == ' ') p++;
  return p;
}

static bool findInt(const char* json, const char* key, int& out) {
  const char* p = findValue(json, key);
  if (!p) return false;
  if (*p == 't') {  // true
    out = 1;
    return true;
  }
  if (*p == 'f') {  // false
    out = 0;
    return true;
  }
  char* end = nullptr;
  long v = strtol(p, &end, 10);
  if (end == p) return false;
  out = (int)v;
  return true;
}

bool parseDpJson(const char* json, DpState& out) {
  if (!json) return false;
  bool found = findInt(json, "d1", out.power);
  findInt(json, "d2", out.mode);
  findInt(json, "d3", out.bright);
  findInt(json, "d4", out.temp);
  const char* p = findValue(json, "d5");
  if (p && *p == '"' && strlen(p) >= 13) {
    char part[5] = {0};
    int vals[3];
    bool ok = true;
    for (int i = 0; i < 3; i++) {
      memcpy(part, p + 1 + i * 4, 4);
      char* end = nullptr;
      vals[i] = (int)strtol(part, &end, 16);
      if (end != part + 4) ok = false;
    }
    if (ok) {
      out.h = vals[0];
      out.s = vals[1];
      out.v = vals[2];
    }
  }
  return found;
}

void rgbToHsv(uint8_t r, uint8_t g, uint8_t b, int& h, int& s, int& v) {
  int mx = r > g ? (r > b ? r : b) : (g > b ? g : b);
  int mn = r < g ? (r < b ? r : b) : (g < b ? g : b);
  int d = mx - mn;
  v = mx * 1000 / 255;
  s = mx == 0 ? 0 : d * 1000 / mx;
  if (d == 0) {
    h = 0;
    return;
  }
  float hf;
  if (mx == r) {
    hf = 60.0f * ((float)(g - b) / d);
  } else if (mx == g) {
    hf = 60.0f * ((float)(b - r) / d + 2.0f);
  } else {
    hf = 60.0f * ((float)(r - g) / d + 4.0f);
  }
  if (hf < 0) hf += 360.0f;
  h = ((int)(hf + 0.5f)) % 360;
}

void hsvToRgb(int h, int s, int v, uint8_t& r, uint8_t& g, uint8_t& b) {
  h = ((h % 360) + 360) % 360;
  float sf = clampInt(s, 0, 1000) / 1000.0f;
  float vf = clampInt(v, 0, 1000) / 1000.0f;
  float c = vf * sf;
  float hh = h / 60.0f;
  float x = c * (1.0f - (float)abs((int)(hh * 1000) % 2000 - 1000) / 1000.0f);
  float rf = 0, gf = 0, bf = 0;
  if (hh < 1) {
    rf = c; gf = x;
  } else if (hh < 2) {
    rf = x; gf = c;
  } else if (hh < 3) {
    gf = c; bf = x;
  } else if (hh < 4) {
    gf = x; bf = c;
  } else if (hh < 5) {
    rf = x; bf = c;
  } else {
    rf = c; bf = x;
  }
  float m = vf - c;
  r = (uint8_t)((rf + m) * 255.0f + 0.5f);
  g = (uint8_t)((gf + m) * 255.0f + 0.5f);
  b = (uint8_t)((bf + m) * 255.0f + 0.5f);
}

}  // namespace lepro
