// Host-side tests for the Lepro protocol library: `pio test -e native`.
//
// Besides fixed vectors (a hello packet captured from the real Lepro app), a
// small simulated bulb checks that pairing and commands work end to end.
#include <string.h>
#include <unity.h>

#include <deque>
#include <string>

#include "lepro_crypto.h"
#include "lepro_dp.h"
#include "lepro_protocol.h"
#include "lepro_session.h"

using namespace lepro;

static Bytes hexBytes(const char* hex) {
  Bytes out(strlen(hex) / 2);
  TEST_ASSERT_TRUE(fromHex(hex, out.data(), out.size()));
  return out;
}

// --- Fixed vectors ---------------------------------------------------------

// Hello captured from the Lepro app talking to a light with MAC 10:20:BA:31:B2:BA.
static const char* CAPTURED_HELLO =
    "8a015a50000010000020c4012a79a0dd031c727eea6cf7c736dc45a764086a2bd4ce293aea2f0264a166";

void test_crc_matches_capture() {
  Bytes pkt = hexBytes(CAPTURED_HELLO);
  uint16_t stored = (uint16_t)((pkt[0] << 8) | pkt[1]);
  TEST_ASSERT_EQUAL_HEX16(stored, crc16(pkt.data() + 2, pkt.size() - 2));
}

void test_mac_key_derivation() {
  uint8_t mac[6];
  TEST_ASSERT_TRUE(parseMac("10:20:BA:31:B2:BA", mac));
  uint8_t key[16];
  deriveMacKey(mac, key);
  TEST_ASSERT_EQUAL_STRING("31b2ba3522130ecff4d2525e6c290bf9", toHex(key, 16).c_str());
  TEST_ASSERT_TRUE(parseMac("10-20-ba-31-b2-ba", mac));
  TEST_ASSERT_FALSE(parseMac("10:20:BA:31:B2", mac));
  TEST_ASSERT_FALSE(parseMac("10:20:BA:31:B2:BA:00", mac));
}

void test_decrypt_captured_hello() {
  Bytes pkt = hexBytes(CAPTURED_HELLO);
  RxAssembler rx;
  Frame f;
  TEST_ASSERT_EQUAL(RxAssembler::COMPLETE, rx.feed(pkt.data(), pkt.size(), f));
  TEST_ASSERT_EQUAL_HEX16(OP_SEARCH, f.opcode);
  TEST_ASSERT_EQUAL(32, f.raw.size());

  uint8_t mac[6], key[16], plain[32];
  parseMac("10:20:BA:31:B2:BA", mac);
  deriveMacKey(mac, key);
  int n = aesDecrypt(key, SEARCH_IV, f.raw.data(), f.raw.size(), plain);
  TEST_ASSERT_EQUAL(16, n);
  TEST_ASSERT_EQUAL_HEX8(0x5a, plain[0]);
  TEST_ASSERT_EQUAL_HEX8(0x5a, plain[1]);
  TEST_ASSERT_EQUAL_HEX8(0xa5, plain[2]);
  TEST_ASSERT_EQUAL_HEX8(0xa5, plain[3]);

  // Re-encrypting the same plaintext must reproduce the captured bytes.
  uint8_t again[32];
  TEST_ASSERT_EQUAL(32, aesEncrypt(key, SEARCH_IV, plain, 16, again));
  TEST_ASSERT_EQUAL_HEX8_ARRAY(f.raw.data(), again, 32);

  // And rebuilding the frame must reproduce the captured packet exactly.
  uint16_t seq = 0;
  std::vector<Bytes> frames = buildFrames(OP_SEARCH, again, 32, false, seq);
  TEST_ASSERT_EQUAL(1, frames.size());
  TEST_ASSERT_EQUAL(pkt.size(), frames[0].size());
  TEST_ASSERT_EQUAL_HEX8_ARRAY(pkt.data(), frames[0].data(), pkt.size());
}

void test_padding_sizes() {
  uint8_t key[16] = {1}, out[64], back[64];
  uint8_t in[32];
  memset(in, 0xab, sizeof(in));
  TEST_ASSERT_EQUAL(16, aesEncrypt(key, MAIN_IV, in, 8, out));   // bond plaintext
  TEST_ASSERT_EQUAL(32, aesEncrypt(key, MAIN_IV, in, 16, out));  // hello: full pad block
  TEST_ASSERT_EQUAL(16, aesDecrypt(key, MAIN_IV, out, 32, back));
  TEST_ASSERT_EQUAL_HEX8_ARRAY(in, back, 16);
  TEST_ASSERT_EQUAL(-1, aesDecrypt(key, MAIN_IV, out, 31, back));
  out[31] ^= 0x55;  // corrupt the padding
  TEST_ASSERT_EQUAL(-1, aesDecrypt(key, MAIN_IV, out, 32, back));
}

void test_session_key() {
  uint8_t mac[6], key[16], s[16];
  parseMac("10:20:BA:31:B2:BA", mac);
  deriveMacKey(mac, key);
  deriveSessionKey(key, 0x67458b6b, s);
  TEST_ASSERT_EQUAL_STRING("31b2ba6b8b4567cff4d2525e6c290bf9", toHex(s, 16).c_str());
}

// lepro-local's "static pairing tokens" are not keys: they decrypt with the
// session key of the captured app session (rand 0x67458b6b from the hello above)
// to the pairing request and plain state queries.
void test_reference_tokens_are_session_messages() {
  uint8_t mac[6], key[16], s[16], plain[64];
  parseMac("10:20:BA:31:B2:BA", mac);
  deriveMacKey(mac, key);
  deriveSessionKey(key, 0x67458b6b, s);
  struct {
    const char* hex;
    const char* text;
    size_t len;
  } v[] = {
      {"b0dd700ab89869f9e0bc7a095fb28430", "\x5a\x5a\xa5\xa5\0\0\0\0", 8},  // "hs" = pairing request
      {"5878cc0961bee4fab7850288e9da39db", "[\"d60\"]", 8},                    // "auth_16"
      {"701b29a0c9befcb57a09225a5bf5d22afb882aa67cf9720c7f61c92690b00157",
       "[\"d1\",\"d2\",\"d3\",\"d4\",\"d5\"]", 27},                          // "auth_32"
      {"e0788f862bc140b66db47649259858c9", "[\"d53\"]", 8},                    // "ctrl_c"
      {"a3a27817fb8b866af077db02350603f0", "\0\0\0\0", 4},                  // "LIGHT_ACK" = result 0
  };
  for (size_t i = 0; i < sizeof(v) / sizeof(v[0]); i++) {
    Bytes ct = hexBytes(v[i].hex);
    int n = aesDecrypt(s, MAIN_IV, ct.data(), ct.size(), plain);
    TEST_ASSERT_EQUAL((int)v[i].len, n);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(v[i].text, plain, v[i].len);
  }
  TEST_ASSERT_EQUAL_HEX8_ARRAY(BOND_PLAIN, "\x5a\x5a\xa5\xa5\0\0\0\0", 8);
}

void test_fragmentation_roundtrip() {
  Bytes payload(200);
  for (size_t i = 0; i < payload.size(); i++) payload[i] = (uint8_t)i;
  uint16_t seq = 5;
  std::vector<Bytes> frames = buildFrames(OP_DP_VALUE, payload.data(), payload.size(), true, seq);
  TEST_ASSERT_EQUAL(2, frames.size());
  TEST_ASSERT_EQUAL(7, seq);
  TEST_ASSERT_EQUAL_HEX8(MAGIC_FIRST_ENC, frames[0][3]);
  TEST_ASSERT_EQUAL_HEX8(0x00, frames[0][6]);
  TEST_ASSERT_EQUAL_HEX8(200, frames[0][7]);  // total length in the opcode slot
  TEST_ASSERT_EQUAL(128, frames[0][9]);
  TEST_ASSERT_EQUAL_HEX8(MAGIC_LAST, frames[1][3]);
  TEST_ASSERT_EQUAL_HEX8(0x11, frames[1][6]);  // real opcode on the last fragment
  TEST_ASSERT_EQUAL_HEX8(0x00, frames[1][7]);
  TEST_ASSERT_EQUAL(72, frames[1][9]);
  TEST_ASSERT_EQUAL_HEX8(0x06, frames[1][5]);  // seq 6

  RxAssembler rx;
  Frame f;
  TEST_ASSERT_EQUAL(RxAssembler::NEED_MORE, rx.feed(frames[0].data(), frames[0].size(), f));
  TEST_ASSERT_EQUAL(RxAssembler::COMPLETE, rx.feed(frames[1].data(), frames[1].size(), f));
  TEST_ASSERT_EQUAL_HEX16(OP_DP_VALUE, f.opcode);
  TEST_ASSERT_EQUAL(200, f.raw.size());
  TEST_ASSERT_EQUAL_HEX8_ARRAY(payload.data(), f.raw.data(), 200);

  // Three fragments with a small chunk size, and a corrupted CRC is dropped.
  seq = 0;
  frames = buildFrames(OP_DP_VALUE, payload.data(), payload.size(), true, seq, 80);
  TEST_ASSERT_EQUAL(3, frames.size());
  TEST_ASSERT_EQUAL_HEX8(MAGIC_MIDDLE_ENC, frames[1][3]);
  Bytes bad = frames[0];
  bad[12] ^= 1;
  TEST_ASSERT_EQUAL(RxAssembler::DROPPED, rx.feed(bad.data(), bad.size(), f));
}

void test_dp_json() {
  DpState st;
  st.power = 1;
  st.mode = 0;
  st.bright = 500;
  st.temp = 300;
  TEST_ASSERT_EQUAL_STRING("{\"d1\":1,\"d2\":0,\"d3\":500,\"d4\":300}", buildDpJson(st).c_str());

  DpState red;
  red.power = 1;
  red.mode = 1;
  red.bright = 1000;
  rgbToHsv(255, 0, 0, red.h, red.s, red.v);
  TEST_ASSERT_EQUAL_STRING("{\"d1\":1,\"d2\":1,\"d3\":1000,\"d5\":\"000003E803E8\"}",
                           buildDpJson(red).c_str());

  DpState off;
  off.power = 0;
  TEST_ASSERT_EQUAL_STRING("{\"d1\":0}", buildDpJson(off).c_str());

  DpState parsed;
  TEST_ASSERT_TRUE(parseDpJson("{\"d1\":true,\"d2\":1,\"d3\":640,\"d5\":\"00780064012C\",\"d50\":\"x\"}", parsed));
  TEST_ASSERT_EQUAL(1, parsed.power);
  TEST_ASSERT_EQUAL(1, parsed.mode);
  TEST_ASSERT_EQUAL(640, parsed.bright);
  TEST_ASSERT_EQUAL(-1, parsed.temp);
  TEST_ASSERT_EQUAL(120, parsed.h);
  TEST_ASSERT_EQUAL(100, parsed.s);
  TEST_ASSERT_EQUAL(300, parsed.v);

  uint8_t r, g, b;
  hsvToRgb(120, 1000, 1000, r, g, b);
  TEST_ASSERT_EQUAL(0, r);
  TEST_ASSERT_EQUAL(255, g);
  TEST_ASSERT_EQUAL(0, b);
}

// --- Simulated bulb ---------------------------------------------------------

static const char* SIM_MAC = "A4:C1:38:12:34:56";

// Behaves like a Lepro B1 as far as it is known: the pairing request (0x1002)
// is accepted in pairing mode (0) and answered 10 otherwise; state queries
// (0x1102, header 0x50) are answered any time. How it takes commands is not
// known yet, so that is configurable.
class SimBulb : public Transport {
 public:
  SimBulb() {
    parseMac(SIM_MAC, mac_);
    deriveMacKey(mac_, macKey_);
  }

  // Bulb behaviour switches.
  bool pairingMode = true;
  bool answerHello = true;
  bool queriesNeedFlag = false;   // answer state queries only with header 0x54
  bool commandsNeedPlain = false;  // apply commands only with header 0x50/0x51..
  bool ackCommands = true;         // send 0x1101 for every command packet
  size_t mtuPayload = 182;

  // What the bulb saw.
  std::vector<std::string> dpReceived;
  int writes = 0;
  bool on = false;

  // Call after each (re)connect: queues what the light sends unasked (a real
  // light sends a short MAC-key encrypted 0x2100 notice).
  void connect() {
    const char* msg = "lepro connect notice 0123456789 abcdefghijklmnopqrstuv";  // 55 bytes
    uint8_t enc[80];
    size_t n = aesEncrypt(macKey_, MAIN_IV, (const uint8_t*)msg, strlen(msg), enc);
    sendBody(OP_NOTICE, enc, n, true);
  }

  bool write(const uint8_t* data, size_t len) override {
    writes++;
    if (len > mtuPayload) return false;
    Frame f;
    if (rx_.feed(data, len, f) != RxAssembler::COMPLETE) {
      // dpValue fragments are acked one by one.
      bool flagged = len > 3 && (data[3] == MAGIC_FIRST_ENC || data[3] == MAGIC_MIDDLE_ENC);
      bool plain = len > 3 && (data[3] == MAGIC_FIRST || data[3] == MAGIC_MIDDLE);
      if (ackCommands && (flagged || plain) && (!commandsNeedPlain || plain)) send(OP_DP_ACK, nullptr, 0, false);
      return true;
    }
    handle(f);
    return true;
  }

  bool receive(Bytes& out, uint32_t timeoutMs) override {
    if (queue_.empty()) {
      now_ += timeoutMs;
      return false;
    }
    out = queue_.front();
    queue_.pop_front();
    now_ += 5;
    return true;
  }
  void sleepMs(uint32_t ms) override { now_ += ms; }
  uint32_t nowMs() override { return now_; }
  size_t maxWriteLen() override { return mtuPayload; }
  uint32_t unixTime() override { return 1764000000u; }
  uint32_t random32() override { return 0x1234abcdu + (rnd_++); }

 private:
  void sendBody(uint16_t op, const uint8_t* body, size_t len, bool markEncrypted) {
    std::vector<Bytes> frames = buildFrames(op, body, len, markEncrypted, txSeq_);
    for (size_t i = 0; i < frames.size(); i++) queue_.push_back(frames[i]);
  }

  void send(uint16_t op, const uint8_t* payload, size_t len, bool encrypt) {
    Bytes body(payload, payload + len);
    if (encrypt) {
      Bytes enc(len + 16);
      size_t n = aesEncrypt(sessionKey_, MAIN_IV, payload, len, enc.data());
      enc.resize(n);
      body = enc;
    }
    sendBody(op, body.data(), body.size(), encrypt);
  }

  void result(uint8_t code) {
    uint8_t r[4] = {0, 0, 0, code};
    send(OP_BOND_RESULT, r, 4, true);
  }

  void handle(const Frame& f) {
    switch (f.opcode) {
      case OP_SEARCH: {
        if (!answerHello) return;
        uint8_t plain[32];
        int n = aesDecrypt(macKey_, SEARCH_IV, f.raw.data(), f.raw.size(), plain);
        TEST_ASSERT_EQUAL(16, n);
        TEST_ASSERT_EQUAL_HEX8(0x5a, plain[0]);
        uint32_t rnd = plain[8] | (plain[9] << 8) | (plain[10] << 16) | ((uint32_t)plain[11] << 24);
        deriveSessionKey(macKey_, rnd, sessionKey_);
        uint8_t info[8] = {0x01, 0x00, (uint8_t)(pairingMode ? 6 : 7), 0, 0, 0, 0, 0};
        send(OP_DEVICE_INFO, info, sizeof(info), true);
        break;
      }
      case OP_REQUEST_BOND: {
        uint8_t plain[32];
        int n = aesDecrypt(sessionKey_, MAIN_IV, f.raw.data(), f.raw.size(), plain);
        if (n != 8 || memcmp(plain, BOND_PLAIN, 8) != 0) {
          result(3);
          break;
        }
        if (pairingMode) {
          pairingMode = false;
          result(0);
          uint8_t note[12] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
          send(OP_CERT, note, sizeof(note), true);
        } else {
          result(10);
        }
        break;
      }
      case OP_DP_QUERY: {
        uint8_t plain[64];
        int n = aesDecrypt(sessionKey_, MAIN_IV, f.raw.data(), f.raw.size(), plain);
        // getDpState: encrypted JSON key list.
        if (n <= 0 || plain[0] != '[') {
          result(3);
          break;
        }
        if (queriesNeedFlag && f.magic != MAGIC_SINGLE_ENC) break;
        std::string st = on ? "{\"d1\":1,\"d2\":0,\"d3\":640,\"d4\":200}" : "{\"d1\":0,\"d2\":0,\"d3\":640,\"d4\":200}";
        Bytes b(st.begin(), st.end());
        b.push_back(0);
        send(OP_DP_STATE, b.data(), b.size(), true);
        break;
      }
      case OP_DP_VALUE: {
        bool plainHeader = f.magic == MAGIC_SINGLE || f.magic == MAGIC_LAST;
        if (commandsNeedPlain && !plainHeader) break;
        uint8_t plain[512];
        int n = aesDecrypt(sessionKey_, MAIN_IV, f.raw.data(), f.raw.size(), plain);
        TEST_ASSERT_TRUE(n > 0);
        TEST_ASSERT_EQUAL_HEX8(0, plain[n - 1]);  // NUL terminated
        std::string json((const char*)plain);
        dpReceived.push_back(json);
        DpState st;
        if (parseDpJson(json.c_str(), st) && st.power >= 0) on = st.power == 1;
        if (ackCommands) send(OP_DP_ACK, nullptr, 0, false);
        break;
      }
      default:
        break;
    }
  }

  uint8_t mac_[6];
  uint8_t macKey_[16];
  uint8_t sessionKey_[16] = {0};
  RxAssembler rx_;
  std::deque<Bytes> queue_;
  uint16_t txSeq_ = 0;
  uint32_t now_ = 0;
  uint32_t rnd_ = 0;
};

static void connectSim(SimBulb& bulb, Session& s, DeviceInfo* info = nullptr) {
  uint8_t mac[6];
  parseMac(SIM_MAC, mac);
  bulb.connect();
  s.begin(mac);
  TEST_ASSERT_TRUE(s.discover(info));
}

void test_sim_pair_and_control() {
  SimBulb bulb;
  Session s(bulb);

  // Pair (pairing mode).
  DeviceInfo info;
  connectSim(bulb, s, &info);
  TEST_ASSERT_EQUAL(6, info.provisioning);
  uint32_t code = 99;
  TEST_ASSERT_EQUAL((int)BondStatus::OK, (int)s.bond(&code));
  TEST_ASSERT_EQUAL(0, code);
  std::string state;
  TEST_ASSERT_TRUE(s.queryState(state));

  // New connection: a second pairing request is refused; control works anyway.
  connectSim(bulb, s, &info);
  TEST_ASSERT_EQUAL(7, info.provisioning);
  TEST_ASSERT_EQUAL((int)BondStatus::ALREADY_PAIRED, (int)s.bond());
  TEST_ASSERT_TRUE(s.sendDp("{\"d1\":1}"));
  TEST_ASSERT_TRUE(bulb.on);

  TEST_ASSERT_TRUE(s.queryState(state));
  DpState st;
  TEST_ASSERT_TRUE(parseDpJson(state.c_str(), st));
  TEST_ASSERT_EQUAL(1, st.power);
  TEST_ASSERT_EQUAL(640, st.bright);

  // A long command is fragmented and still arrives intact.
  std::string longJson = "{\"d1\":1,\"d2\":1,\"d3\":1000,\"d5\":\"000003E803E8\",\"pad\":\"";
  longJson += std::string(150, 'x');
  longJson += "\"}";
  TEST_ASSERT_TRUE(s.sendDp(longJson));
  TEST_ASSERT_EQUAL_STRING(longJson.c_str(), bulb.dpReceived.back().c_str());

  TEST_ASSERT_TRUE(s.sendDp("{\"d1\":0}"));
  TEST_ASSERT_FALSE(bulb.on);
}

void test_sim_already_paired() {
  SimBulb bulb;
  bulb.pairingMode = false;
  Session s(bulb);
  connectSim(bulb, s);
  uint32_t code = 0;
  TEST_ASSERT_EQUAL((int)BondStatus::ALREADY_PAIRED, (int)s.bond(&code));
  TEST_ASSERT_EQUAL(10, code);
}

// State queries go out with header 0x50 like lepro-local; a light that wants
// 0x54 is still read, and the working variant is remembered.
void test_sim_state_query_header_fallback() {
  SimBulb bulb;
  bulb.pairingMode = false;
  bulb.queriesNeedFlag = true;
  Session s(bulb);
  connectSim(bulb, s);
  std::string state;
  TEST_ASSERT_TRUE(s.queryState(state));
  int before = bulb.writes;
  TEST_ASSERT_TRUE(s.queryState(state));
  TEST_ASSERT_EQUAL(before + 1, bulb.writes);  // straight to the working variant
}

// Commands go out with header 0x54; a light that only takes 0x50 gets the
// command again with that header, and it is remembered.
void test_sim_command_header_fallback() {
  SimBulb bulb;
  bulb.pairingMode = false;
  bulb.commandsNeedPlain = true;
  Session s(bulb);
  connectSim(bulb, s);
  TEST_ASSERT_TRUE(s.dpFlagged());
  TEST_ASSERT_TRUE(s.sendDp("{\"d1\":1}"));
  TEST_ASSERT_TRUE(bulb.on);
  TEST_ASSERT_FALSE(s.dpFlagged());
  int before = bulb.writes;
  TEST_ASSERT_TRUE(s.sendDp("{\"d1\":0}"));
  TEST_ASSERT_FALSE(bulb.on);
  TEST_ASSERT_EQUAL(before + 1, bulb.writes);
}

// A light that applies commands without acknowledging them: sendDp reports
// failure, but the state shows the change (the controller checks this).
void test_sim_silent_commands() {
  SimBulb bulb;
  bulb.pairingMode = false;
  bulb.ackCommands = false;
  Session s(bulb);
  connectSim(bulb, s);
  TEST_ASSERT_FALSE(s.sendDp("{\"d1\":1}"));
  TEST_ASSERT_TRUE(bulb.on);
  std::string state;
  TEST_ASSERT_TRUE(s.queryState(state));
  DpState st;
  TEST_ASSERT_TRUE(parseDpJson(state.c_str(), st));
  TEST_ASSERT_EQUAL(1, st.power);
  TEST_ASSERT_TRUE(s.sendDpWith("{\"d1\":0}", s.dpFlagged(), false));
  TEST_ASSERT_FALSE(bulb.on);
}

void test_sim_small_mtu() {
  SimBulb bulb;
  bulb.mtuPayload = 60;  // forces fragments of 50 bytes
  Session s(bulb);
  connectSim(bulb, s);
  TEST_ASSERT_TRUE(s.sendDp("{\"d1\":1,\"d2\":1,\"d3\":1000,\"d5\":\"000003E803E8\"}"));
  TEST_ASSERT_TRUE(bulb.on);
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_crc_matches_capture);
  RUN_TEST(test_mac_key_derivation);
  RUN_TEST(test_decrypt_captured_hello);
  RUN_TEST(test_padding_sizes);
  RUN_TEST(test_session_key);
  RUN_TEST(test_fragmentation_roundtrip);
  RUN_TEST(test_dp_json);
  RUN_TEST(test_reference_tokens_are_session_messages);
  RUN_TEST(test_sim_pair_and_control);
  RUN_TEST(test_sim_already_paired);
  RUN_TEST(test_sim_state_query_header_fallback);
  RUN_TEST(test_sim_command_header_fallback);
  RUN_TEST(test_sim_silent_commands);
  RUN_TEST(test_sim_small_mtu);
  return UNITY_END();
}
