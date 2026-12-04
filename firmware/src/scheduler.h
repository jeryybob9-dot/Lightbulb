// Daily/weekly schedules, stored on the ESP32 so they run even when your
// phone and the internet are off (the clock is set via NTP after boot).
//
// JSON format (also used by the web page and MQTT):
// [{"id":1,"name":"Wake up","enabled":true,"days":[1,2,3,4,5],"time":"07:00",
//   "action":"on","brightness":100,"color_temp":4000,"fade":15}]
//   days:   0 = Sunday ... 6 = Saturday
//   action: "on"  - switch on (optionally at brightness / colour temp),
//                   fading in over `fade` minutes
//           "off" - switch off, fading out over `fade` minutes
//           "dim" - change brightness / colour temp only if the light is on
#pragma once

#include <Arduino.h>

#include <vector>

enum class ScheduleAction : uint8_t { On, Off, Dim };

struct ScheduleEntry {
  uint16_t id = 0;
  String name;
  bool enabled = true;
  uint8_t days = 0x7f;  // bit 0 = Sunday
  uint8_t hour = 0;
  uint8_t minute = 0;
  ScheduleAction action = ScheduleAction::On;
  int16_t brightness = -1;  // 1..100, -1 = unchanged
  int32_t kelvin = -1;      // -1 = unchanged
  uint16_t fadeMinutes = 0;
};

class Scheduler {
 public:
  static const size_t kMaxEntries = 24;

  void begin();
  void loop();

  String toJson();
  bool fromJson(const String& json, String& err);  // replaces all entries and saves
  bool timeValid() const;
  // e.g. "Mon 07:00 - Wake up" or "" if nothing is scheduled.
  String nextEventText();
  uint32_t changeCounter() const { return changes_; }

 private:
  bool parse(const String& json, std::vector<ScheduleEntry>& list, String& err);
  void runEntry(const ScheduleEntry& e);
  void save();

  std::vector<ScheduleEntry> entries_;
  long lastMinute_ = -1;  // minutes since epoch already handled
  uint32_t changes_ = 0;
  uint32_t lastCheckMs_ = 0;
};

extern Scheduler scheduler;
