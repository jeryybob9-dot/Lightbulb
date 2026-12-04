#include "scheduler.h"

#include <ArduinoJson.h>
#include <Preferences.h>
#include <time.h>

#include "light.h"
#include "log.h"

Scheduler scheduler;

static const char* kDayNames[7] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};

static const char* actionName(ScheduleAction a) {
  switch (a) {
    case ScheduleAction::On:
      return "on";
    case ScheduleAction::Off:
      return "off";
    case ScheduleAction::Dim:
      return "dim";
  }
  return "on";
}

bool Scheduler::timeValid() const { return time(nullptr) > 1700000000; }

void Scheduler::begin() {
  Preferences p;
  String json = "[]";
  if (p.begin("sched", true)) {
    json = p.getString("list", "[]");
    p.end();
  }
  String err;
  if (!parse(json, entries_, err)) {
    LOG("stored schedules unreadable (%s) - starting empty", err.c_str());
    entries_.clear();
  }
  LOG("%u schedule(s) loaded", (unsigned)entries_.size());
}

void Scheduler::save() {
  Preferences p;
  if (p.begin("sched", false)) {
    p.putString("list", toJson());
    p.end();
  }
}

String Scheduler::toJson() {
  JsonDocument doc;
  JsonArray arr = doc.to<JsonArray>();
  for (size_t i = 0; i < entries_.size(); i++) {
    const ScheduleEntry& e = entries_[i];
    JsonObject o = arr.add<JsonObject>();
    o["id"] = e.id;
    o["name"] = e.name;
    o["enabled"] = e.enabled;
    JsonArray days = o["days"].to<JsonArray>();
    for (int d = 0; d < 7; d++) {
      if (e.days & (1 << d)) days.add(d);
    }
    char t[8];
    snprintf(t, sizeof(t), "%02u:%02u", e.hour, e.minute);
    o["time"] = t;
    o["action"] = actionName(e.action);
    if (e.brightness > 0) o["brightness"] = e.brightness;
    if (e.kelvin > 0) o["color_temp"] = e.kelvin;
    o["fade"] = e.fadeMinutes;
  }
  String out;
  serializeJson(doc, out);
  return out;
}

bool Scheduler::fromJson(const String& json, String& err) {
  std::vector<ScheduleEntry> list;
  if (!parse(json, list, err)) return false;
  entries_ = list;
  save();
  changes_++;
  return true;
}

bool Scheduler::parse(const String& json, std::vector<ScheduleEntry>& list, String& err) {
  JsonDocument doc;
  DeserializationError de = deserializeJson(doc, json);
  if (de) {
    err = String("invalid JSON: ") + de.c_str();
    return false;
  }
  JsonArrayConst arr = doc.as<JsonArrayConst>();
  if (arr.isNull()) {
    err = "expected a JSON array of schedules";
    return false;
  }
  if (arr.size() > kMaxEntries) {
    err = String("at most ") + kMaxEntries + " schedules";
    return false;
  }
  list.clear();
  uint16_t nextId = 1;
  for (JsonObjectConst o : arr) {
    uint16_t id = o["id"] | 0;
    if (id >= nextId) nextId = id + 1;
  }
  for (JsonObjectConst o : arr) {
    ScheduleEntry e;
    e.id = o["id"] | 0;
    if (e.id == 0) e.id = nextId++;
    e.name = (const char*)(o["name"] | "");
    if (e.name.length() > 40) e.name = e.name.substring(0, 40);
    e.enabled = o["enabled"] | true;

    const char* t = o["time"] | "";
    int h = -1, m = -1;
    if (sscanf(t, "%d:%d", &h, &m) != 2 || h < 0 || h > 23 || m < 0 || m > 59) {
      err = String("bad time \"") + t + "\" (use HH:MM, 24-hour)";
      return false;
    }
    e.hour = (uint8_t)h;
    e.minute = (uint8_t)m;

    e.days = 0;
    JsonVariantConst days = o["days"];
    if (days.is<JsonArrayConst>()) {
      for (JsonVariantConst d : days.as<JsonArrayConst>()) {
        int v = d | -1;
        if (v >= 0 && v <= 6) e.days |= (uint8_t)(1 << v);
      }
    } else if (days.is<int>()) {
      e.days = (uint8_t)(days.as<int>() & 0x7f);
    } else {
      e.days = 0x7f;
    }
    if (e.days == 0) {
      err = "each schedule needs at least one day";
      return false;
    }

    String action = (const char*)(o["action"] | "on");
    action.toLowerCase();
    if (action == "on") {
      e.action = ScheduleAction::On;
    } else if (action == "off") {
      e.action = ScheduleAction::Off;
    } else if (action == "dim" || action == "set") {
      e.action = ScheduleAction::Dim;
    } else {
      err = "action must be on, off or dim";
      return false;
    }
    int bri = o["brightness"] | -1;
    e.brightness = (int16_t)(bri < 0 ? -1 : (bri < 1 ? 1 : (bri > 100 ? 100 : bri)));
    int k = o["color_temp"] | -1;
    e.kelvin = k > 0 ? k : -1;
    int fade = o["fade"] | 0;
    e.fadeMinutes = (uint16_t)(fade < 0 ? 0 : (fade > 240 ? 240 : fade));
    if (e.action == ScheduleAction::Dim && e.brightness < 0 && e.kelvin < 0) {
      err = "a dim schedule needs a brightness or colour temperature";
      return false;
    }
    list.push_back(e);
  }
  return true;
}

void Scheduler::runEntry(const ScheduleEntry& e) {
  LightCommand c;
  c.source = "schedule";
  c.transitionMs = (uint32_t)e.fadeMinutes * 60000UL;
  switch (e.action) {
    case ScheduleAction::On:
      c.power = 1;
      c.brightness = e.brightness;
      c.kelvin = e.kelvin;
      break;
    case ScheduleAction::Off:
      c.power = 0;
      break;
    case ScheduleAction::Dim:
      c.brightness = e.brightness;
      c.kelvin = e.kelvin;
      c.onlyIfOn = true;
      break;
  }
  LOG("schedule \"%s\" (%02u:%02u): %s%s", e.name.c_str(), e.hour, e.minute, actionName(e.action),
      e.fadeMinutes ? " with fade" : "");
  light.apply(c);
}

void Scheduler::loop() {
  if (millis() - lastCheckMs_ < 1000) return;
  lastCheckMs_ = millis();
  if (!timeValid()) return;

  time_t now = time(nullptr);
  long minuteNow = (long)(now / 60);
  if (lastMinute_ < 0 || minuteNow - lastMinute_ > 15 || minuteNow < lastMinute_) {
    // First valid time (or a big clock jump): start from now, don't replay.
    lastMinute_ = minuteNow - 1;
  }
  while (lastMinute_ < minuteNow) {
    lastMinute_++;
    time_t t = (time_t)lastMinute_ * 60;
    struct tm lt;
    localtime_r(&t, &lt);
    for (size_t i = 0; i < entries_.size(); i++) {
      const ScheduleEntry& e = entries_[i];
      if (!e.enabled) continue;
      if (!(e.days & (1 << lt.tm_wday))) continue;
      if (e.hour == lt.tm_hour && e.minute == lt.tm_min) runEntry(e);
    }
  }
}

String Scheduler::nextEventText() {
  if (!timeValid() || entries_.empty()) return "";
  time_t now = time(nullptr);
  struct tm today;
  localtime_r(&now, &today);
  time_t best = 0;
  const ScheduleEntry* bestEntry = nullptr;
  int bestDay = 0;
  for (int offset = 0; offset <= 7; offset++) {
    struct tm day = today;
    day.tm_mday += offset;
    day.tm_hour = 12;
    day.tm_min = 0;
    day.tm_sec = 0;
    day.tm_isdst = -1;
    time_t noon = mktime(&day);
    struct tm dl;
    localtime_r(&noon, &dl);
    for (size_t i = 0; i < entries_.size(); i++) {
      const ScheduleEntry& e = entries_[i];
      if (!e.enabled || !(e.days & (1 << dl.tm_wday))) continue;
      struct tm c = dl;
      c.tm_hour = e.hour;
      c.tm_min = e.minute;
      c.tm_sec = 0;
      c.tm_isdst = -1;
      time_t when = mktime(&c);
      if (when > now && (!bestEntry || when < best)) {
        best = when;
        bestEntry = &e;
        bestDay = dl.tm_wday;
      }
    }
    if (bestEntry) break;  // later days can only be later
  }
  if (!bestEntry) return "";
  char buf[24];
  snprintf(buf, sizeof(buf), "%s %02u:%02u - ", kDayNames[bestDay], bestEntry->hour, bestEntry->minute);
  String s(buf);
  s += bestEntry->name.length() ? bestEntry->name : String("turn ") + actionName(bestEntry->action);
  return s;
}
