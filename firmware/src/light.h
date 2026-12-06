// Owns the bulb: a background task that keeps the real bulb in step with the
// wanted ("desired") state, runs fades, pairing, scanning and diagnostics.
//
// Every other part of the firmware (web page, MQTT, schedules, serial console)
// only calls apply() / request*() which return immediately. Rapid changes
// (e.g. dragging a slider) are merged so only the latest value is sent.
#pragma once

#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#include <vector>

#include "ble_link.h"
#include "bulb_store.h"

enum class LightMode : uint8_t { White = 0, Colour = 1 };

struct LightState {
  bool on = false;
  uint8_t brightness = 100;  // 1..100 %
  LightMode mode = LightMode::White;
  uint16_t kelvin = 2700;
  uint8_t r = 255, g = 160, b = 60;
  bool brightnessKnown = false;
  bool kelvinKnown = false;
};

struct LightCommand {
  int8_t power = -1;          // -1 unchanged, 0 off, 1 on, 2 toggle
  int16_t brightness = -1;    // 0..100 (0 = off)
  int32_t kelvin = -1;        // colour temperature -> white mode
  bool hasColour = false;     // r/g/b -> colour mode
  uint8_t r = 0, g = 0, b = 0;
  bool white = false;         // switch back to white mode
  uint32_t transitionMs = 0;  // fade duration
  bool onlyIfOn = false;      // "dim" schedules: don't switch a light on
  const char* source = "app";
};

enum class LinkState : uint8_t { NotPaired, Idle, Connecting, Connected, Pairing, Scanning, Error };
const char* linkStateText(LinkState s);

struct LightStatus {
  LightState state;    // what we are driving the bulb to
  bool pending = false;  // not yet confirmed by the bulb
  bool fading = false;
  bool paired = false;
  LinkState link = LinkState::NotPaired;
  String error;
  String message;  // last notable event, e.g. "Paired!"
  String bulbAddress;
  String bulbName;
  int provisioning = -1;
  int rssi = 0;
  uint16_t mtu = 0;
  uint32_t lastOkMs = 0;
};

class LightController {
 public:
  TaskHandle_t taskHandle() const { return task_; }
  void begin();

  // Thread-safe, non-blocking.
  void apply(const LightCommand& cmd);
  LightStatus status();
  std::vector<ScanEntry> scanResults();
  uint32_t changeCounter() const { return changes_; }

  void requestScan();
  void requestPair(const String& address);
  void requestForget();
  void requestReconnect();
  void requestRefresh();
  void requestDiagnose(const String& address);
  bool requestImport(const String& json, String& err);

 private:
  enum class ActionType : uint8_t { Scan, Pair, Forget, Reconnect, Refresh, Diagnose, Import };
  struct Action {
    ActionType type;
    char arg[24];
  };
  struct Fade {
    bool active = false;
    uint8_t from = 0, to = 0;
    uint32_t startMs = 0, durationMs = 0, lastStepMs = 0;
    uint8_t lastPct = 0;
    uint8_t restoreBri = 100;
    bool offAtEnd = false;
  };

  static void taskEntry(void* arg);
  void run();
  void handleAction(const Action& a);
  void doPair(const String& address);
  void doScan(uint32_t seconds, bool quiet = false);
  void stepFade();
  void syncState();
  void maintainLink();
  bool ensureSession(String& err);
  // Reads the state, or sends a test command if the bulb doesn't report it.
  bool tryControl();
  bool stateMatches(const std::string& json);
  bool probeCommands();
  bool sendCommand(const std::string& json);
  bool silentBulb_ = false;  // applies commands without acknowledging them
  void closeSession();
  void readBulbState();
  std::string buildDp(const LightState& s);
  void touch();  // bump change counter
  void setLink(LinkState s);
  void setError(const String& e);
  void postAction(ActionType t, const char* arg = "");
  bool findInScan(const String& address, uint8_t& addrType);

  SemaphoreHandle_t mu_ = nullptr;
  QueueHandle_t actions_ = nullptr;
  TaskHandle_t task_ = nullptr;
  volatile uint32_t changes_ = 0;

  // Guarded by mu_.
  LightState desired_;
  uint32_t desiredVersion_ = 0;
  uint32_t appliedVersion_ = 0;
  bool forceSend_ = false;
  Fade fade_;
  LightStatus status_;
  std::vector<ScanEntry> scan_;
  StoredBulb pendingImport_;

  // Task-only.
  BleLink ble_;
  lepro::Session* session_ = nullptr;
  StoredBulb bulb_;
  bool sessionReady_ = false;
  bool stateQueried_ = false;
  std::string lastSentJson_;
  uint32_t lastActivityMs_ = 0;
  uint32_t retryAtMs_ = 0;
  uint8_t failures_ = 0;
};

extern LightController light;
