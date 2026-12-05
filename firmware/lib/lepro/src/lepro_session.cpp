#include "lepro_session.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "lepro_crypto.h"

namespace lepro {

static const uint16_t AUTH_REPLY_OPS[] = {OP_BOND_RESULT, OP_ALT_ACK, OP_DP_STATE};
static const size_t AUTH_REPLY_COUNT = sizeof(AUTH_REPLY_OPS) / sizeof(AUTH_REPLY_OPS[0]);

bool tokensFromBondPayload(const uint8_t* payload, size_t len, Credentials& out) {
  if (len < 64) return false;
  memcpy(out.hs, payload, 16);
  memcpy(out.auth16, payload + 16, 16);
  memcpy(out.auth32, payload + 32, 32);
  memcpy(out.ctrlC, CTRL_C_TOKEN, 16);
  memcpy(out.ctrlD, CTRL_D_TOKEN, 16);
  return true;
}

const char* bondStatusText(BondStatus s) {
  switch (s) {
    case BondStatus::OK:
      return "paired";
    case BondStatus::NO_ANSWER:
      return "the light did not answer the pairing request";
    case BondStatus::ALREADY_PAIRED:
      return "the light refused: it is already paired (put it in pairing mode first)";
    case BondStatus::REJECTED:
      return "the light rejected the pairing request";
    case BondStatus::NO_KEYS:
      return "paired, but the light never sent its keys";
    case BondStatus::LINK_ERROR:
      return "Bluetooth write failed";
  }
  return "unknown";
}

Session::Session(Transport& t, LogFn log) : t_(t), log_(log) {}

void Session::logf(const char* fmt, ...) {
  if (!log_) return;
  char buf[200];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  log_(buf);
}

void Session::begin(const uint8_t mac[6]) {
  memcpy(mac_, mac, 6);
  deriveMacKey(mac_, macKey_);
  memcpy(sessionKey_, macKey_, 16);
  sessionRand_ = 0;
  seq_ = 0;
  rx_.reset();
  recorded_.clear();
  recording_ = false;
  keyFrames_.clear();
  bondAccepted_ = false;
  err_.clear();
}

void Session::logHex(const char* what, const Bytes& data, size_t maxBytes) {
  // Printable text (e.g. JSON) is easier to read as text.
  size_t n = data.size();
  while (n > 0 && data[n - 1] == 0) n--;
  bool text = n > 0;
  for (size_t i = 0; i < n && text; i++) text = data[i] >= 0x20 && data[i] < 0x7f;
  if (text) {
    logf("%s text: %.*s", what, (int)(n > 100 ? 100 : n), (const char*)data.data());
    return;
  }
  size_t shown = data.size() > maxBytes ? maxBytes : data.size();
  for (size_t off = 0; off < shown; off += 32) {
    size_t len = shown - off > 32 ? 32 : shown - off;
    logf("%s [%u] %s", what, (unsigned)off, toHex(data.data() + off, len).c_str());
  }
}

bool Session::pollOnce(uint32_t timeoutMs, Frame& out) {
  Bytes raw;
  if (!t_.receive(raw, timeoutMs)) return false;
  RxAssembler::Result r = rx_.feed(raw.data(), raw.size(), out);
  if (r == RxAssembler::DROPPED) {
    logf("rx: dropped %u-byte notification (bad CRC or format)", (unsigned)raw.size());
    return false;
  }
  if (r != RxAssembler::COMPLETE) return false;
  decryptFrame(out, sessionKey_);
  if (recording_ && recorded_.size() < 48) recorded_.push_back(out);
  if (out.opcode == OP_BOND_KEYS && keyFrames_.size() < 6) {
    KeyFrame k;
    k.frame = out;
    k.afterBond = bondAccepted_;
    keyFrames_.push_back(k);
    if (verbose_ && keyFrames_.size() <= 2) {
      logf("0x2100 %s: %u bytes as sent, %s", bondAccepted_ ? "after pairing" : "at connect",
           (unsigned)out.raw.size(), out.decrypted ? "decrypts" : "does not decrypt");
      logHex("  sent", out.raw);
      if (out.decrypted) logHex("  decrypted", out.payload);
    }
  } else if (verbose_ && out.opcode == OP_CERT) {
    logHex(out.decrypted ? "0x2000 decrypted" : "0x2000 as sent", out.payload, 64);
  }
  return true;
}

bool Session::waitFor(const uint16_t* ops, size_t nOps, uint32_t timeoutMs, Frame* out) {
  uint32_t start = t_.nowMs();
  for (;;) {
    uint32_t elapsed = t_.nowMs() - start;
    if (elapsed >= timeoutMs) return false;
    Frame f;
    if (!pollOnce(timeoutMs - elapsed, f)) continue;
    for (size_t i = 0; i < nOps; i++) {
      if (f.opcode == ops[i]) {
        if (out) *out = f;
        return true;
      }
    }
    logf("rx: op %04x (%u bytes) while waiting", f.opcode, (unsigned)f.payload.size());
  }
}

void Session::drain(uint32_t ms) {
  uint32_t start = t_.nowMs();
  for (;;) {
    uint32_t elapsed = t_.nowMs() - start;
    if (elapsed >= ms) return;
    Frame f;
    if (pollOnce(ms - elapsed, f)) {
      logf("rx: op %04x (%u bytes)", f.opcode, (unsigned)f.payload.size());
    }
  }
}

bool Session::sendMessage(uint16_t opcode, const uint8_t* payload, size_t len, bool markEncrypted,
                          bool waitAckEach) {
  size_t maxWrite = t_.maxWriteLen();
  size_t chunk = cfg_.maxChunk;
  if (maxWrite > FRAME_HEADER && maxWrite - FRAME_HEADER < chunk) chunk = maxWrite - FRAME_HEADER;
  std::vector<Bytes> frames = buildFrames(opcode, payload, len, markEncrypted, seq_, chunk);
  for (size_t i = 0; i < frames.size(); i++) {
    if (frames[i].size() > maxWrite) {
      err_ = "frame larger than the Bluetooth MTU allows";
      logf("tx: %u-byte frame exceeds max write %u", (unsigned)frames[i].size(), (unsigned)maxWrite);
      return false;
    }
    if (!t_.write(frames[i].data(), frames[i].size())) {
      err_ = "Bluetooth write failed";
      return false;
    }
    t_.sleepMs(cfg_.sendDelayMs);
    if (waitAckEach) {
      const uint16_t ack = OP_DP_ACK;
      if (!waitFor(&ack, 1, cfg_.notifyTimeoutMs, nullptr)) {
        err_ = "light did not acknowledge the command";
        return false;
      }
    }
  }
  return true;
}

bool Session::discover(DeviceInfo* info) {
  drain(300);
  sessionRand_ = t_.random32();
  deriveSessionKey(macKey_, sessionRand_, sessionKey_);

  uint8_t plain[16];
  buildHelloPlain(0, sessionRand_, t_.unixTime(), plain);
  uint8_t enc[32];
  size_t n = aesEncrypt(macKey_, SEARCH_IV, plain, sizeof(plain), enc);
  if (!sendMessage(OP_SEARCH, enc, n, false, false)) return false;

  Frame f;
  const uint16_t op = OP_DEVICE_INFO;
  bool got = waitFor(&op, 1, cfg_.discoveryWaitMs, &f);
  if (got) {
    int prov = f.payload.size() > 2 ? f.payload[2] : -1;
    logf("hello answered (provisioning=%d, %u bytes)", prov, (unsigned)f.payload.size());
    if (info) {
      info->received = true;
      info->provisioning = prov;
      info->payload = f.payload;
    }
  } else {
    logf("no answer to hello");
    if (info) info->received = false;
  }
  drain(1000);  // optional 0x2000 certificate frame
  return got;
}

BondStatus Session::bond(Credentials& out, uint32_t* resultCode) {
  recording_ = true;
  recorded_.clear();

  uint8_t enc[16];
  size_t n = aesEncrypt(sessionKey_, MAIN_IV, BOND_PLAIN, sizeof(BOND_PLAIN), enc);
  if (!sendMessage(OP_REQUEST_BOND, enc, n, false, false)) {
    recording_ = false;
    return BondStatus::LINK_ERROR;
  }
  bondAccepted_ = true;  // 0x2100 from now on counts as "after pairing"

  static const uint16_t ops[] = {OP_BOND_RESULT, OP_ALT_ACK};
  Frame resp;
  if (!waitFor(ops, 2, 5000, &resp)) {
    recording_ = false;
    err_ = bondStatusText(BondStatus::NO_ANSWER);
    return BondStatus::NO_ANSWER;
  }

  bool ack = (resp.raw.size() >= 16 && memcmp(resp.raw.data(), LIGHT_ACK, 16) == 0) ||
             (resp.payload.size() >= 16 && memcmp(resp.payload.data(), LIGHT_ACK, 16) == 0);
  uint32_t code = 0xffffffff;
  if (resp.payload.size() >= 4) {
    code = ((uint32_t)resp.payload[0] << 24) | ((uint32_t)resp.payload[1] << 16) |
           ((uint32_t)resp.payload[2] << 8) | resp.payload[3];
  }
  if (resultCode) *resultCode = code;
  logf("bond answer op %04x code %u payload %s", resp.opcode, (unsigned)code,
       toHex(resp.payload.data(), resp.payload.size() > 16 ? 16 : resp.payload.size()).c_str());

  if (!ack && code != 0 && code != 7) {
    recording_ = false;
    BondStatus st = (code == 3 || code == 10) ? BondStatus::ALREADY_PAIRED : BondStatus::REJECTED;
    err_ = bondStatusText(st);
    return st;
  }

  drain(cfg_.bondWaitMs);
  recording_ = false;
  recorded_.clear();

  std::vector<KeyCandidate> c = keyCandidates(false);
  if (c.empty()) {
    err_ = bondStatusText(BondStatus::NO_KEYS);
    return BondStatus::NO_KEYS;
  }
  memcpy(out.mac, mac_, 6);
  tokensFromBondPayload(c[0].blob, 64, out);
  logf("pairing accepted; %u possible key set(s), first: %s", (unsigned)c.size(), c[0].source.c_str());
  return BondStatus::OK;
}

std::vector<KeyCandidate> Session::keyCandidates(bool preferDecrypted) const {
  std::vector<KeyCandidate> out;
  struct Adder {
    std::vector<KeyCandidate>& out;
    bool afterBond;
    void operator()(const Bytes& b, const char* src) {
      if (b.size() < 64) return;
      for (size_t i = 0; i < out.size(); i++) {
        if (memcmp(out[i].blob, b.data(), 64) == 0) return;
      }
      KeyCandidate k;
      memcpy(k.blob, b.data(), 64);
      k.source = src;
      k.afterBond = afterBond;
      out.push_back(k);
    }
  };
  // 1. Sent after the pairing request (what lepro-local expects first).
  for (size_t i = 0; i < keyFrames_.size(); i++) {
    const Frame& f = keyFrames_[i].frame;
    if (!keyFrames_[i].afterBond) continue;
    Adder add = {out, true};
    if (f.decrypted) add(f.payload, "0x2100 after pairing, decrypted");
    add(f.raw, "0x2100 after pairing, as sent");
  }
  // 2. Sent as soon as the connection opened.
  for (size_t i = 0; i < keyFrames_.size(); i++) {
    const Frame& f = keyFrames_[i].frame;
    if (keyFrames_[i].afterBond) continue;
    Adder add = {out, false};
    if (preferDecrypted && f.decrypted) add(f.payload, "0x2100 at connect, decrypted");
    add(f.raw, "0x2100 at connect, as sent");
    if (!preferDecrypted && f.decrypted) add(f.payload, "0x2100 at connect, decrypted");
  }
  return out;
}

// A 0x1003 / 0xAAAA answer carrying a non-zero result code (0 and 7 mean OK).
static bool isRejection(const Frame& f, uint32_t& code) {
  if (f.opcode != OP_BOND_RESULT && f.opcode != OP_ALT_ACK) return false;
  if (f.payload.size() >= 16 && memcmp(f.payload.data(), LIGHT_ACK, 16) == 0) return false;
  if (f.payload.size() < 4) return false;
  code = ((uint32_t)f.payload[0] << 24) | ((uint32_t)f.payload[1] << 16) |
         ((uint32_t)f.payload[2] << 8) | f.payload[3];
  return code != 0 && code != 7;
}

AuthResult Session::checkAuth(const Credentials& c) {
  if (!sendMessage(OP_DP_QUERY, c.hs, sizeof(c.hs), false, false)) return AuthResult::LINK_ERROR;
  Frame f;
  if (!waitFor(AUTH_REPLY_OPS, AUTH_REPLY_COUNT, cfg_.authWaitMs, &f)) {
    err_ = "light did not answer the handshake (wrong keys? pair again)";
    return AuthResult::NO_ANSWER;
  }
  logf("handshake answer op %04x %s", f.opcode,
       toHex(f.payload.data(), f.payload.size() > 16 ? 16 : f.payload.size()).c_str());
  uint32_t code = 0;
  if (isRejection(f, code)) {
    err_ = "the light rejected the keys (code " + std::to_string((unsigned long)code) + ") - pair again";
    return AuthResult::REJECTED;
  }
  if (!sendMessage(OP_DP_QUERY, c.auth32, sizeof(c.auth32), false, false)) return AuthResult::LINK_ERROR;
  Frame f2;
  if (waitFor(AUTH_REPLY_OPS, AUTH_REPLY_COUNT, cfg_.notifyTimeoutMs, &f2)) {
    logf("auth answer op %04x %s", f2.opcode,
         toHex(f2.payload.data(), f2.payload.size() > 16 ? 16 : f2.payload.size()).c_str());
    if (isRejection(f2, code)) {
      err_ = "the light rejected the keys (code " + std::to_string((unsigned long)code) + ") - pair again";
      return AuthResult::REJECTED;
    }
  }
  return AuthResult::ACCEPTED;
}

bool Session::authenticate(const Credentials& c) { return checkAuth(c) == AuthResult::ACCEPTED; }

bool Session::sendDp(const std::string& json) {
  Bytes plain(json.begin(), json.end());
  plain.push_back(0);  // the app NUL-terminates the JSON before padding
  Bytes enc(plain.size() + 16);
  size_t n = aesEncrypt(sessionKey_, MAIN_IV, plain.data(), plain.size(), enc.data());
  if (n == 0) {
    err_ = "encryption failed";
    return false;
  }
  logf("tx dp %s", json.c_str());
  return sendMessage(OP_DP_VALUE, enc.data(), n, true, true);
}

void Session::commit(const Credentials& c) {
  if (sendMessage(OP_DP_QUERY, c.auth16, sizeof(c.auth16), false, false)) {
    waitFor(AUTH_REPLY_OPS, AUTH_REPLY_COUNT, cfg_.commitWaitMs, nullptr);
  }
  if (sendMessage(OP_DP_QUERY, c.auth32, sizeof(c.auth32), false, false)) {
    waitFor(AUTH_REPLY_OPS, AUTH_REPLY_COUNT, cfg_.commitWaitMs, nullptr);
  }
  for (uint8_t i = 0; i < cfg_.commitRounds; i++) {
    if (sendMessage(OP_DP_QUERY, c.ctrlC, sizeof(c.ctrlC), false, false)) {
      waitFor(AUTH_REPLY_OPS, AUTH_REPLY_COUNT, cfg_.commitWaitMs, nullptr);
    }
    if (sendMessage(OP_DP_QUERY, c.ctrlD, sizeof(c.ctrlD), false, false)) {
      waitFor(AUTH_REPLY_OPS, AUTH_REPLY_COUNT, cfg_.commitWaitMs, nullptr);
    }
  }
}

bool Session::queryState(std::string& json) {
  static const char* query = "[\"d1\",\"d2\",\"d3\",\"d4\",\"d5\"]";
  Bytes plain(query, query + strlen(query));
  plain.push_back(0);
  Bytes enc(plain.size() + 16);
  size_t n = aesEncrypt(sessionKey_, MAIN_IV, plain.data(), plain.size(), enc.data());
  if (!sendMessage(OP_DP_QUERY, enc.data(), n, true, false)) return false;

  uint32_t start = t_.nowMs();
  for (;;) {
    uint32_t elapsed = t_.nowMs() - start;
    if (elapsed >= cfg_.notifyTimeoutMs) return false;
    Frame f;
    const uint16_t op = OP_DP_STATE;
    if (!waitFor(&op, 1, cfg_.notifyTimeoutMs - elapsed, &f)) return false;
    if (f.decrypted && !f.payload.empty() && f.payload[0] == '{') {
      json.assign(f.payload.begin(), f.payload.end());
      while (!json.empty() && json.back() == '\0') json.pop_back();
      return true;
    }
  }
}

}  // namespace lepro
