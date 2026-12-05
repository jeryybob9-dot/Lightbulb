#include "lepro_session.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "lepro_crypto.h"

namespace lepro {

const char* bondStatusText(BondStatus s) {
  switch (s) {
    case BondStatus::OK:
      return "paired";
    case BondStatus::NO_ANSWER:
      return "the light did not answer the pairing request";
    case BondStatus::ALREADY_PAIRED:
      return "the light refused the pairing request (code 10: not in pairing mode)";
    case BondStatus::REJECTED:
      return "the light rejected the pairing request";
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
  if (verbose_ && (out.opcode == OP_NOTICE || out.opcode == OP_CERT)) {
    logf("op %04x: %u bytes, %s", out.opcode, (unsigned)out.raw.size(),
         out.decrypted ? "decrypted" : "not encrypted with the session key");
    logHex(out.decrypted ? "  decrypted" : "  as sent", out.payload, 64);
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

BondStatus Session::bond(uint32_t* resultCode) {
  if (resultCode) *resultCode = 0xffffffff;
  uint8_t enc[16];
  size_t n = aesEncrypt(sessionKey_, MAIN_IV, BOND_PLAIN, sizeof(BOND_PLAIN), enc);
  if (!sendMessage(OP_REQUEST_BOND, enc, n, false, false)) return BondStatus::LINK_ERROR;

  static const uint16_t ops[] = {OP_BOND_RESULT, OP_ALT_ACK};
  Frame resp;
  if (!waitFor(ops, 2, cfg_.bondWaitMs, &resp)) {
    err_ = bondStatusText(BondStatus::NO_ANSWER);
    return BondStatus::NO_ANSWER;
  }
  uint32_t code = 0xffffffff;
  if (resp.decrypted && resp.payload.size() >= 4) {
    code = ((uint32_t)resp.payload[0] << 24) | ((uint32_t)resp.payload[1] << 16) |
           ((uint32_t)resp.payload[2] << 8) | resp.payload[3];
  }
  if (resultCode) *resultCode = code;
  logf("pairing answer op %04x code %d payload %s", resp.opcode, (int)code,
       toHex(resp.payload.data(), resp.payload.size() > 16 ? 16 : resp.payload.size()).c_str());
  drain(cfg_.afterBondMs);  // a short 0x2000 usually follows

  if (code == 0 || code == 7) return BondStatus::OK;
  BondStatus st = code == 10 ? BondStatus::ALREADY_PAIRED : BondStatus::REJECTED;
  err_ = bondStatusText(st);
  return st;
}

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

int Session::checkIn() {
  uint8_t enc[16];
  size_t n = aesEncrypt(sessionKey_, MAIN_IV, BOND_PLAIN, sizeof(BOND_PLAIN), enc);
  if (!sendMessage(OP_DP_QUERY, enc, n, false, false)) return LINK_LOST;
  static const uint16_t ops[] = {OP_BOND_RESULT, OP_ALT_ACK, OP_DP_STATE};
  Frame f;
  if (!waitFor(ops, 3, cfg_.bondWaitMs, &f)) {
    logf("check-in: no answer");
    return NO_ANSWER;
  }
  int code = 0;
  if (f.decrypted && f.payload.size() >= 4) {
    code = (int)(((uint32_t)f.payload[0] << 24) | ((uint32_t)f.payload[1] << 16) |
                 ((uint32_t)f.payload[2] << 8) | f.payload[3]);
  }
  logf("check-in answer op %04x code %d payload %s", f.opcode, code,
       toHex(f.payload.data(), f.payload.size() > 16 ? 16 : f.payload.size()).c_str());
  return code;
}

bool Session::queryState(std::string& json) {
  if (queryOnce(queryFlagged_, json)) return true;
  if (!queryOnce(!queryFlagged_, json)) return false;
  queryFlagged_ = !queryFlagged_;
  logf("state query works with header %s", queryFlagged_ ? "0x54" : "0x50");
  return true;
}

bool Session::queryOnce(bool flagged, std::string& json) {
  static const char* query = "[\"d1\",\"d2\",\"d3\",\"d4\",\"d5\"]";
  Bytes plain(query, query + strlen(query));
  plain.push_back(0);
  Bytes enc(plain.size() + 16);
  size_t n = aesEncrypt(sessionKey_, MAIN_IV, plain.data(), plain.size(), enc.data());
  if (!sendMessage(OP_DP_QUERY, enc.data(), n, flagged, false)) return false;

  uint32_t start = t_.nowMs();
  for (;;) {
    uint32_t elapsed = t_.nowMs() - start;
    if (elapsed >= cfg_.notifyTimeoutMs) return false;
    Frame f;
    static const uint16_t ops[] = {OP_DP_STATE, OP_BOND_RESULT, OP_ALT_ACK};
    if (!waitFor(ops, 3, cfg_.notifyTimeoutMs - elapsed, &f)) return false;
    if (f.opcode == OP_DP_STATE && f.decrypted && !f.payload.empty() && f.payload[0] == '{') {
      json.assign(f.payload.begin(), f.payload.end());
      while (!json.empty() && json.back() == '\0') json.pop_back();
      return true;
    }
    logf("state query answered op %04x %s", f.opcode,
         toHex(f.payload.data(), f.payload.size() > 16 ? 16 : f.payload.size()).c_str());
    if (f.opcode != OP_DP_STATE) return false;  // a result code: refused
  }
}

}  // namespace lepro
