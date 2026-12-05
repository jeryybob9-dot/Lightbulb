#include "light.h"

#include "app_config.h"
#include "lepro_crypto.h"
#include "lepro_dp.h"
#include "log.h"
#include "mqtt_link.h"

LightController light;

namespace {

const uint32_t kFadeStepMs = 2000;   // at most one brightness step per 2 s during fades
const uint8_t kMaxFailures = 6;      // then drop the command (bulb off at the wall?)

class Lock {
 public:
  explicit Lock(SemaphoreHandle_t m) : m_(m) { xSemaphoreTakeRecursive(m_, portMAX_DELAY); }
  ~Lock() { xSemaphoreGiveRecursive(m_); }

 private:
  SemaphoreHandle_t m_;
};

void sessionLog(const char* msg) { logPrintf("ble: %s", msg); }

int clampInt(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }

int kelvinToDevice(int k) {
  int t = (k - CT_MIN_KELVIN) * 1000 / (CT_MAX_KELVIN - CT_MIN_KELVIN);
  t = clampInt(t, 0, 1000);
  return CT_INVERT ? 1000 - t : t;
}

int deviceToKelvin(int t) {
  t = clampInt(t, 0, 1000);
  if (CT_INVERT) t = 1000 - t;
  return CT_MIN_KELVIN + t * (CT_MAX_KELVIN - CT_MIN_KELVIN) / 1000;
}

String macToAddress(const uint8_t mac[6]) {
  char buf[18];
  snprintf(buf, sizeof(buf), "%02x:%02x:%02x:%02x:%02x:%02x", mac[0], mac[1], mac[2], mac[3], mac[4],
           mac[5]);
  return String(buf);
}

}  // namespace

const char* linkStateText(LinkState s) {
  switch (s) {
    case LinkState::NotPaired:
      return "not paired";
    case LinkState::Idle:
      return "idle";
    case LinkState::Connecting:
      return "connecting";
    case LinkState::Connected:
      return "connected";
    case LinkState::Pairing:
      return "pairing";
    case LinkState::Scanning:
      return "scanning";
    case LinkState::Error:
      return "error";
  }
  return "?";
}

void LightController::begin() {
  mu_ = xSemaphoreCreateRecursiveMutex();
  actions_ = xQueueCreate(8, sizeof(Action));
  xTaskCreate(taskEntry, "bulb", 12288, this, 2, &task_);
}

void LightController::taskEntry(void* arg) { static_cast<LightController*>(arg)->run(); }

void LightController::touch() { changes_ = changes_ + 1; }

void LightController::setLink(LinkState s) {
  Lock l(mu_);
  if (status_.link != s) {
    status_.link = s;
    touch();
  }
}

void LightController::setError(const String& e) {
  {
    Lock l(mu_);
    status_.error = e;
    touch();
  }
  if (e.length()) LOG("error: %s", e.c_str());
}

static void setMessage(LightStatus& st, const String& m) { st.message = m; }

LightStatus LightController::status() {
  Lock l(mu_);
  LightStatus s = status_;
  s.state = desired_;
  s.pending = desiredVersion_ != appliedVersion_;
  s.fading = fade_.active;
  return s;
}

std::vector<ScanEntry> LightController::scanResults() {
  Lock l(mu_);
  return scan_;
}

void LightController::postAction(ActionType t, const char* arg) {
  Action a;
  a.type = t;
  strncpy(a.arg, arg ? arg : "", sizeof(a.arg) - 1);
  a.arg[sizeof(a.arg) - 1] = 0;
  xQueueSend(actions_, &a, 0);
  if (task_) xTaskNotifyGive(task_);
}

void LightController::requestScan() { postAction(ActionType::Scan); }
void LightController::requestPair(const String& address) { postAction(ActionType::Pair, address.c_str()); }
void LightController::requestForget() { postAction(ActionType::Forget); }
void LightController::requestReconnect() { postAction(ActionType::Reconnect); }
void LightController::requestRefresh() { postAction(ActionType::Refresh); }
void LightController::requestDiagnose(const String& address) {
  postAction(ActionType::Diagnose, address.c_str());
}

bool LightController::requestImport(const String& json, String& err) {
  StoredBulb b;
  if (!bulbStoreParseImport(json.c_str(), b, err)) return false;
  {
    Lock l(mu_);
    pendingImport_ = b;
  }
  postAction(ActionType::Import);
  return true;
}

// ----------------------------------------------------------------- apply ---

void LightController::apply(const LightCommand& cmd) {
  Lock l(mu_);
  LightState& d = desired_;

  if (cmd.power >= 0 || cmd.brightness >= 0) fade_.active = false;

  if (cmd.onlyIfOn && !d.on) {
    // Remember the new level for the next time the light is switched on.
    if (cmd.brightness > 0) {
      d.brightness = (uint8_t)clampInt(cmd.brightness, 1, 100);
      d.brightnessKnown = true;
    }
    if (cmd.kelvin > 0) {
      d.kelvin = (uint16_t)clampInt(cmd.kelvin, CT_MIN_KELVIN, CT_MAX_KELVIN);
      d.kelvinKnown = true;
      d.mode = LightMode::White;
    }
    desiredVersion_++;
    touch();
    if (task_) xTaskNotifyGive(task_);
    return;
  }

  bool targetOn = d.on;
  if (cmd.power == 0) targetOn = false;
  if (cmd.power == 1) targetOn = true;
  if (cmd.power == 2) targetOn = !d.on;

  int targetBri = cmd.brightness;
  if (targetBri == 0) {
    targetOn = false;
    targetBri = -1;
  } else if (targetBri > 0 && cmd.power < 0) {
    targetOn = true;
  }
  if (cmd.kelvin > 0) {
    d.kelvin = (uint16_t)clampInt(cmd.kelvin, CT_MIN_KELVIN, CT_MAX_KELVIN);
    d.kelvinKnown = true;
    d.mode = LightMode::White;
    if (cmd.power < 0) targetOn = true;
  }
  if (cmd.hasColour) {
    d.r = cmd.r;
    d.g = cmd.g;
    d.b = cmd.b;
    d.mode = LightMode::Colour;
    if (cmd.power < 0) targetOn = true;
  }
  if (cmd.white) d.mode = LightMode::White;

  uint8_t finalBri = targetBri > 0 ? (uint8_t)clampInt(targetBri, 1, 100) : d.brightness;
  bool changesLevel = targetOn != d.on || (targetOn && finalBri != d.brightness);

  if (cmd.transitionMs > 0 && changesLevel) {
    Fade f;
    f.active = true;
    f.startMs = millis();
    f.lastStepMs = f.startMs;
    f.durationMs = cmd.transitionMs;
    if (targetOn && !d.on) {  // fade in from 1 %
      f.from = 1;
      f.to = finalBri;
      d.on = true;
      d.brightness = 1;
      d.brightnessKnown = true;
    } else if (!targetOn) {  // fade out, then switch off
      f.from = d.brightness;
      f.to = 1;
      f.offAtEnd = true;
      f.restoreBri = d.brightness;
    } else {
      f.from = d.brightness;
      f.to = finalBri;
    }
    f.lastPct = d.brightness;
    fade_ = f;
    LOG("%s: fade %u%% -> %u%%%s over %lus", cmd.source, f.from, f.to, f.offAtEnd ? " then off" : "",
        (unsigned long)(cmd.transitionMs / 1000));
  } else {
    d.on = targetOn;
    if (targetBri > 0) {
      d.brightness = finalBri;
      d.brightnessKnown = true;
    }
  }
  if (cmd.power >= 0) forceSend_ = true;
  desiredVersion_++;
  touch();
  if (task_) xTaskNotifyGive(task_);
}

// ------------------------------------------------------------------ task ---

void LightController::run() {
  ble_.begin(DEVICE_NAME);
  session_ = new lepro::Session(ble_, sessionLog);
  session_->config().sendDelayMs = LEPRO_SEND_DELAY_MS;

  if (bulbStoreLoad(bulb_)) {
    Lock l(mu_);
    status_.paired = true;
    status_.bulbAddress = macToAddress(bulb_.creds.mac);
    status_.bulbName = bulb_.name;
    status_.link = LinkState::Idle;
    LOG("paired bulb: %s %s", status_.bulbAddress.c_str(), bulb_.name.c_str());
  } else {
    Lock l(mu_);
    status_.link = LinkState::NotPaired;
    LOG("no bulb paired yet - open the web page and press Find bulb");
  }
  touch();

  for (;;) {
    ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(250));
    Action a;
    while (xQueueReceive(actions_, &a, 0) == pdTRUE) handleAction(a);
    if (!bulb_.paired) continue;
    stepFade();
    syncState();
    maintainLink();
  }
}

void LightController::handleAction(const Action& a) {
  switch (a.type) {
    case ActionType::Scan:
      closeSession();
      doScan(6);
      break;
    case ActionType::Pair:
      doPair(String(a.arg));
      break;
    case ActionType::Forget: {
      closeSession();
      bulbStoreForget();
      bulb_ = StoredBulb();
      Lock l(mu_);
      status_.paired = false;
      status_.bulbAddress = "";
      status_.bulbName = "";
      status_.error = "";
      status_.link = LinkState::NotPaired;
      setMessage(status_, "Bulb forgotten");
      appliedVersion_ = desiredVersion_;
      touch();
      LOG("bulb forgotten");
      break;
    }
    case ActionType::Reconnect: {
      closeSession();
      failures_ = 0;
      retryAtMs_ = 0;
      stateQueried_ = false;
      if (!bulb_.paired) break;
      String err;
      if (ensureSession(err)) {
        Lock l(mu_);
        status_.error = "";
        setMessage(status_, "Connected to the bulb");
        touch();
      } else {
        setError(err);
        setLink(LinkState::Error);
      }
      break;
    }
    case ActionType::Refresh: {
      if (!bulb_.paired) break;
      String err;
      if (ensureSession(err)) {
        stateQueried_ = true;
        readBulbState();
        lastActivityMs_ = millis();
      } else {
        setError(err);
      }
      break;
    }
    case ActionType::Diagnose: {
      String addr = String(a.arg);
      if (addr.length() == 0 && bulb_.paired) addr = macToAddress(bulb_.creds.mac);
      if (addr.length() == 0) {
        setError("Diagnose: pick a device from the scan list first");
        break;
      }
      addr.toLowerCase();
      closeSession();
      uint8_t type = bulb_.paired ? bulb_.addrType : 0;
      if (!findInScan(addr, type)) {
        doScan(4);
        findInScan(addr, type);
      }
      ble_.dumpGatt(addr.c_str(), type);
      Lock l(mu_);
      setMessage(status_, "Diagnose finished - see the log");
      status_.link = bulb_.paired ? LinkState::Idle : LinkState::NotPaired;
      touch();
      break;
    }
    case ActionType::Import: {
      StoredBulb b;
      {
        Lock l(mu_);
        b = pendingImport_;
      }
      closeSession();
      bulbStoreSave(b);
      bulb_ = b;
      stateQueried_ = false;
      failures_ = 0;
      retryAtMs_ = 0;
      Lock l(mu_);
      status_.paired = true;
      status_.bulbAddress = macToAddress(b.creds.mac);
      status_.bulbName = b.name;
      status_.error = "";
      status_.link = LinkState::Idle;
      setMessage(status_, "Keys imported");
      appliedVersion_ = desiredVersion_;
      touch();
      LOG("imported keys for %s", status_.bulbAddress.c_str());
      break;
    }
  }
}

void LightController::doScan(uint32_t seconds, bool quiet) {
  setLink(LinkState::Scanning);
  LOG("scanning for %lus...", (unsigned long)seconds);
  std::vector<ScanEntry> found = ble_.scan(seconds);
  int lepro = 0;
  for (size_t i = 0; i < found.size(); i++) {
    if (found[i].lepro) {
      lepro++;
      LOG("  %s  %s  %d dBm", found[i].address.c_str(), found[i].name.c_str(), found[i].rssi);
    }
  }
  LOG("scan done: %u devices, %d look like Lepro lights", (unsigned)found.size(), lepro);
  Lock l(mu_);
  scan_ = found;
  status_.link = bulb_.paired ? LinkState::Idle : LinkState::NotPaired;
  if (!quiet) {
    setMessage(status_, String("Found ") + found.size() + " Bluetooth devices, " + lepro +
                            " look like Lepro lights");
  }
  touch();
}

bool LightController::findInScan(const String& address, uint8_t& addrType) {
  Lock l(mu_);
  for (size_t i = 0; i < scan_.size(); i++) {
    if (address.equalsIgnoreCase(scan_[i].address.c_str())) {
      addrType = scan_[i].addrType;
      return true;
    }
  }
  return false;
}

void LightController::doPair(const String& address) {
  String addr = address;
  addr.trim();
  addr.toLowerCase();
  uint8_t mac[6];
  if (!lepro::parseMac(addr.c_str(), mac)) {
    setError("Pairing: \"" + address + "\" is not a Bluetooth address");
    return;
  }
  closeSession();
  {
    Lock l(mu_);
    status_.link = LinkState::Pairing;
    status_.error = "";
    setMessage(status_, "Pairing with " + addr + " ...");
    touch();
  }
  LOG("pairing with %s", addr.c_str());

  uint8_t type = 0;
  if (!findInScan(addr, type)) {
    doScan(5);
    if (!findInScan(addr, type)) {
      setError("Pairing: bulb not found. Power-cycle it, keep it close and try again.");
      setLink(bulb_.paired ? LinkState::Idle : LinkState::NotPaired);
      return;
    }
    setLink(LinkState::Pairing);
  }
  String name;
  {
    Lock l(mu_);
    for (size_t i = 0; i < scan_.size(); i++) {
      if (addr.equalsIgnoreCase(scan_[i].address.c_str())) name = scan_[i].name.c_str();
    }
  }

  std::string e;
  if (!ble_.connect(addr.c_str(), type, e)) {
    setError(String("Pairing: ") + e.c_str());
    setLink(bulb_.paired ? LinkState::Idle : LinkState::NotPaired);
    return;
  }
  session_->begin(mac);
  session_->setVerbose(true);
  lepro::DeviceInfo info;
  if (!session_->discover(&info)) {
    session_->setVerbose(false);
    ble_.disconnect();
    setError("Pairing: the device did not answer the Lepro hello. Is this the bulb?");
    setLink(bulb_.paired ? LinkState::Idle : LinkState::NotPaired);
    return;
  }
  if (info.provisioning >= 0) {
    LOG("bulb setup state: %d (%s)", info.provisioning,
        info.provisioning == 6 ? "waiting to be added" : info.provisioning == 7 ? "set up in the Lepro app" : "?");
  }
  // A bulb set up in the Lepro app talks right away. If it doesn't, try the
  // real pairing request (works in pairing mode).
  bool works = tryControl();
  if (!works) {
    uint32_t code = 0;
    lepro::BondStatus st = session_->bond(&code);
    if (st == lepro::BondStatus::OK) works = tryControl();
  }
  session_->setVerbose(false);
  bool commandsOk = works && probeCommands();
  ble_.disconnect();
  sessionReady_ = false;
  if (!works) {
    setError("Pairing failed: the bulb answered but ignored commands. Copy the log and send it over.");
    setLink(bulb_.paired ? LinkState::Idle : LinkState::NotPaired);
    return;
  }

  lepro::Credentials creds;
  memcpy(creds.mac, mac, 6);
  StoredBulb nb;
  nb.paired = true;
  nb.creds = creds;
  nb.addrType = type;
  nb.name = name;
  if (!bulbStoreSave(nb)) LOG("warning: could not save the pairing to flash");
  bulb_ = nb;
  stateQueried_ = false;
  failures_ = 0;
  retryAtMs_ = 0;
  {
    Lock l(mu_);
    status_.paired = true;
    status_.bulbAddress = addr;
    status_.bulbName = name;
    appliedVersion_ = desiredVersion_;  // drop anything queued before pairing
    setMessage(status_, "Paired - testing a new connection ...");
    touch();
  }
  LOG("paired with %s, testing a new connection", addr.c_str());
  delay(1000);
  String err;
  if (!ensureSession(err)) {
    setError("Paired, but reconnecting failed: " + err);
    return;
  }
  lastActivityMs_ = millis();
  if (!tryControl()) {
    setError("Paired, but the bulb did not answer on a new connection. Copy the log and send it over.");
  } else if (!commandsOk) {
    stateQueried_ = true;
    readBulbState();
    setError("Paired - the bridge can read the bulb, but it ignored test commands. Copy the log and send it over.");
  } else {
    stateQueried_ = true;
    readBulbState();
    Lock l(mu_);
    status_.error = "";
    setMessage(status_, "Paired! You can control the light now.");
    touch();
  }
}

bool LightController::tryControl() {
  std::string js;
  if (session_->queryState(js)) {
    LOG("the bulb reports %s", js.c_str());
    return true;
  }
  // No state answer: a harmless test command (on) shows whether it listens.
  if (session_->sendDp("{\"d1\":1}")) {
    LOG("the bulb took a test command (switched on)");
    return true;
  }
  LOG("the bulb ignored a test command");
  return false;
}

// True if the bulb's reported state has every value set in `json`.
bool LightController::stateMatches(const std::string& json) {
  lepro::DpState want, got;
  if (!lepro::parseDpJson(json.c_str(), want)) return false;
  std::string js;
  if (!session_->queryState(js) || !lepro::parseDpJson(js.c_str(), got)) return false;
  auto near = [](int w, int g, int tol) { return w < 0 || (g >= 0 && abs(w - g) <= tol); };
  bool ok = near(want.power, got.power, 0);
  if (ok && want.power != 0) {
    ok = near(want.mode, got.mode, 0) && near(want.bright, got.bright, 15) &&
         near(want.temp, got.temp, 15) && near(want.h, got.h, 3) && near(want.s, got.s, 15) &&
         near(want.v, got.v, 15);
  }
  if (!ok) LOG("bulb state is %s", js.c_str());
  return ok;
}

// Pairing diagnostics: changes the brightness briefly (or switches the light on
// if it is off), checks what the bulb did, and restores it. Learns which header
// works and whether the bulb acknowledges commands.
bool LightController::probeCommands() {
  std::string js;
  lepro::DpState st;
  if (!session_->queryState(js) || !lepro::parseDpJson(js.c_str(), st)) return false;
  lepro::DpState test = st, restore = st;
  if (st.power == 1) {
    test.bright = st.bright > 500 ? st.bright / 2 : (st.bright < 10 ? 500 : st.bright * 2);
    if (test.bright > 1000) test.bright = 1000;
    if (st.mode == 1) {  // colour: brightness is the V of d5
      test.v = st.v > 500 ? st.v / 2 : 1000;
      test.bright = -1;
      restore.bright = -1;
    } else {
      test.h = test.s = test.v = -1;
      restore.h = restore.s = restore.v = -1;
    }
  } else {
    test = lepro::DpState();
    test.power = 1;
    restore = lepro::DpState();
    restore.power = 0;
  }
  std::string t = lepro::buildDpJson(test), r = lepro::buildDpJson(restore);
  for (int i = 0; i < 2; i++) {
    bool flagged = i == 0;
    bool acked = session_->sendDpWith(t, flagged, true);
    bool applied = stateMatches(t);
    LOG("command test, header %s: %s, %s", flagged ? "0x54" : "0x50",
        acked ? "acknowledged" : "not acknowledged", applied ? "applied" : "not applied");
    if (acked || applied) {
      session_->setDpFlagged(flagged);
      silentBulb_ = !acked;
      session_->sendDpWith(r, flagged, acked);
      if (silentBulb_) LOG("this bulb does not acknowledge commands; the bridge checks its state instead");
      return true;
    }
  }
  return false;
}

// Sends a command. Bulbs that don't acknowledge are checked by reading back
// their state.
bool LightController::sendCommand(const std::string& json) {
  if (!silentBulb_) {
    if (session_->sendDp(json)) return true;
    if (!ble_.isConnected() || !stateMatches(json)) return false;
    silentBulb_ = true;
    LOG("the bulb applied the command without acknowledging it; checking its state from now on");
    return true;
  }
  for (int i = 0; i < 2; i++) {
    if (!session_->sendDpWith(json, session_->dpFlagged(), false)) return false;
    if (stateMatches(json)) return true;
    if (!ble_.isConnected()) return false;
    session_->setDpFlagged(!session_->dpFlagged());
    LOG("command not applied - trying header %s", session_->dpFlagged() ? "0x54" : "0x50");
  }
  return false;
}

bool LightController::ensureSession(String& err) {
  if (sessionReady_ && ble_.isConnected()) return true;
  closeSession();
  setLink(LinkState::Connecting);
  String addr = macToAddress(bulb_.creds.mac);
  std::string e;
  if (!ble_.connect(addr.c_str(), bulb_.addrType, e)) {
    // The address type may be wrong (imported keys) - look for the bulb.
    uint8_t type = bulb_.addrType;
    if (failures_ < 2) {
      doScan(4, true);
      setLink(LinkState::Connecting);
    }
    if (findInScan(addr, type) && type != bulb_.addrType) {
      LOG("bulb address type is %u, updating", type);
      bulb_.addrType = type;
      bulbStoreSave(bulb_);
      e.clear();
      ble_.connect(addr.c_str(), type, e);
    }
    if (!ble_.isConnected()) {
      err = e.c_str();
      setLink(LinkState::Error);
      return false;
    }
  }
  session_->begin(bulb_.creds.mac);
  lepro::DeviceInfo info;
  session_->discover(&info);
  {
    Lock l(mu_);
    status_.provisioning = info.provisioning;
    status_.mtu = ble_.mtu();
    status_.rssi = ble_.rssi();
  }
  sessionReady_ = true;
  lastActivityMs_ = millis();
  setLink(LinkState::Connected);
  return true;
}

void LightController::closeSession() {
  ble_.disconnect();
  sessionReady_ = false;
  stateQueried_ = false;
}

void LightController::readBulbState() {
  std::string js;
  if (!session_->queryState(js)) {
    LOG("bulb did not report its state (fine - using the last known state)");
    return;
  }
  LOG("bulb state: %s", js.c_str());
  lepro::DpState st;
  if (!lepro::parseDpJson(js.c_str(), st)) return;

  Lock l(mu_);
  if (desiredVersion_ != appliedVersion_ || fade_.active) return;  // a command is on its way
  LightState s = desired_;
  if (st.power >= 0) s.on = st.power == 1;
  if (st.mode == 0) s.mode = LightMode::White;
  if (st.mode == 1) s.mode = LightMode::Colour;
  if (st.bright >= 10) {
    s.brightness = (uint8_t)clampInt((st.bright + 5) / 10, 1, 100);
    s.brightnessKnown = true;
  }
  if (st.temp >= 0) {
    s.kelvin = (uint16_t)deviceToKelvin(st.temp);
    s.kelvinKnown = true;
  }
  if (st.h >= 0 && st.s >= 0) {
    lepro::hsvToRgb(st.h, st.s, 1000, s.r, s.g, s.b);
    if (s.mode == LightMode::Colour && st.v >= 10) {
      s.brightness = (uint8_t)clampInt((st.v + 5) / 10, 1, 100);
      s.brightnessKnown = true;
    }
  }
  desired_ = s;
  lastSentJson_ = buildDp(s);
  touch();
}

std::string LightController::buildDp(const LightState& s) {
  lepro::DpState d;
  if (!s.on) {
    d.power = 0;
    return lepro::buildDpJson(d);
  }
  d.power = 1;
  int dev = clampInt(s.brightness * 10, 10, 1000);
  if (s.mode == LightMode::Colour) {
    int h, sat, v;
    lepro::rgbToHsv(s.r, s.g, s.b, h, sat, v);
    d.mode = 1;
    d.bright = dev;
    d.h = h;
    d.s = sat;
    d.v = dev;
  } else {
    if (s.brightnessKnown || s.kelvinKnown) d.mode = 0;
    if (s.brightnessKnown) d.bright = dev;
    if (s.kelvinKnown) d.temp = kelvinToDevice(s.kelvin);
  }
  return lepro::buildDpJson(d);
}

void LightController::stepFade() {
  Lock l(mu_);
  if (!fade_.active) return;
  uint32_t now = millis();
  uint32_t elapsed = now - fade_.startMs;
  if (elapsed >= fade_.durationMs) {
    desired_.brightness = fade_.to;
    desired_.brightnessKnown = true;
    if (fade_.offAtEnd) {
      desired_.on = false;
      desired_.brightness = fade_.restoreBri;  // next "on" uses the old level
    }
    fade_.active = false;
    desiredVersion_++;
    touch();
    LOG("fade finished");
    return;
  }
  int pct = fade_.from + (int)((long)(fade_.to - fade_.from) * (long)elapsed / (long)fade_.durationMs);
  pct = clampInt(pct, 1, 100);
  if (pct != fade_.lastPct && now - fade_.lastStepMs >= kFadeStepMs) {
    desired_.brightness = (uint8_t)pct;
    desired_.brightnessKnown = true;
    fade_.lastPct = (uint8_t)pct;
    fade_.lastStepMs = now;
    desiredVersion_++;
    touch();
  }
}

void LightController::syncState() {
  LightState target;
  uint32_t ver;
  bool force;
  {
    Lock l(mu_);
    if (desiredVersion_ == appliedVersion_) return;
    if ((int32_t)(millis() - retryAtMs_) < 0) return;
    target = desired_;
    ver = desiredVersion_;
    force = forceSend_;
    forceSend_ = false;
  }

  std::string json = buildDp(target);
  if (!force && json == lastSentJson_) {
    Lock l(mu_);
    appliedVersion_ = ver;
    touch();
    return;
  }

  String err;
  bool ok = false;
  for (int attempt = 0; attempt < 2 && !ok; attempt++) {
    if (!ensureSession(err)) break;
    if (sendCommand(json)) {
      ok = true;
    } else {
      err = session_->lastError().c_str();
      LOG("command failed (%s), reconnecting", err.c_str());
      closeSession();
      delay(1500);  // give the bulb time to advertise again
    }
  }
  lastActivityMs_ = millis();

  Lock l(mu_);
  if (ok) {
    appliedVersion_ = ver;
    lastSentJson_ = json;
    failures_ = 0;
    status_.error = "";
    status_.lastOkMs = millis();
    status_.rssi = ble_.rssi();
    status_.link = LinkState::Connected;
  } else {
    failures_++;
    if (force) forceSend_ = true;
    if (failures_ >= kMaxFailures) {
      LOG("giving up on this command after %u attempts", failures_);
      appliedVersion_ = ver;
      failures_ = 0;
      lastSentJson_.clear();
      status_.error = "Bulb unreachable, command dropped: " + err;
    } else {
      uint32_t backoff = 5000UL << (failures_ - 1);
      if (backoff > 60000) backoff = 60000;
      retryAtMs_ = millis() + backoff;
      status_.error = err + " - retrying in " + String(backoff / 1000) + " s";
    }
    status_.link = LinkState::Error;
    LOG("error: %s", status_.error.c_str());
  }
  touch();
}

void LightController::maintainLink() {
  bool connected = ble_.isConnected();
  if (sessionReady_ && !connected) {
    LOG("bulb disconnected");
    sessionReady_ = false;
    setLink(LinkState::Idle);
  }
  if (connected) {
    bool busy;
    {
      Lock l(mu_);
      busy = fade_.active || desiredVersion_ != appliedVersion_;
    }
    if (!busy && sessionReady_ && !stateQueried_) {
      // Once per connection, when nothing else is waiting: read the real state.
      stateQueried_ = true;
      readBulbState();
      lastActivityMs_ = millis();
    }
    if (!BULB_KEEP_CONNECTED && !busy &&
        millis() - lastActivityMs_ > (uint32_t)BULB_IDLE_DISCONNECT_S * 1000UL) {
      LOG("idle - disconnecting from the bulb");
      closeSession();
      setLink(LinkState::Idle);
    } else if (!BULB_KEEP_CONNECTED && !busy && mqttLink.needsMemory() &&
               millis() - lastActivityMs_ > 5000) {
      // TLS needs about 40 KB of internal RAM; a Bluetooth connection uses a lot.
      LOG("disconnecting from the bulb so MQTT has memory to reconnect");
      closeSession();
      setLink(LinkState::Idle);
      mqttLink.retrySoon();
    }
  } else if (BULB_KEEP_CONNECTED && (int32_t)(millis() - retryAtMs_) >= 0) {
    String err;
    if (!ensureSession(err)) {
      retryAtMs_ = millis() + 30000;
      setError(err);
    } else {
      setError("");
    }
  }
}
