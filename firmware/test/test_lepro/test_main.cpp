// Host-side tests for the Lepro protocol library: `pio test -e native`.
//
// Besides fixed vectors (a hello packet captured from the real Lepro app), a
// small simulated bulb checks that pairing, auth and commands work end to end.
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

class SimBulb : public Transport {
 public:
  SimBulb() {
    parseMac(SIM_MAC, mac_);
    deriveMacKey(mac_, macKey_);
    for (int i = 0; i < 64; i++) bondKeys_[i] = (uint8_t)(0x40 + i);
  }

  // Bulb behaviour switches.
  bool pairingMode = true;
  bool answerHello = true;
  size_t mtuPayload = 182;
  // Some lights push the keys only when a client connects (before the hello),
  // never after the pairing request. keysAtConnect=1: the keys are the
  // ciphertext of a short MAC-key encrypted message; 2: the keys are the
  // decrypted content of an 80-byte message.
  int keysAtConnect = 0;
  bool rejectWrongAuth = false;  // answer unknown tokens with result code 3

  // Call after each (re)connect: queues what the light sends unasked.
  void connect() {
    authed_ = false;
    if (keysAtConnect == 1) {
      const char* msg = "lepro connect notice 0123456789 abcdefghijklmnopqrstuv";  // 55 bytes
      uint8_t enc[80];
      size_t n = aesEncrypt(macKey_, MAIN_IV, (const uint8_t*)msg, strlen(msg), enc);
      TEST_ASSERT_EQUAL(64, n);
      if (pairingMode) memcpy(bondKeys_, enc, 64);  // these become the keys at pairing
      else enc[0] ^= 0x55;                           // a paired light sends something else
      sendBody(OP_BOND_KEYS, enc, n, true);
    } else if (keysAtConnect == 2) {
      uint8_t enc[96];
      size_t n = aesEncrypt(macKey_, MAIN_IV, bondKeys_, 64, enc);
      TEST_ASSERT_EQUAL(80, n);
      sendBody(OP_BOND_KEYS, enc, n, true);
    }
  }

  // What the bulb saw.
  std::vector<std::string> dpReceived;
  int handshakesOk = 0;
  int commitTokens = 0;
  int writes = 0;
  bool on = false;

  const uint8_t* bondKeys() const { return bondKeys_; }

  bool write(const uint8_t* data, size_t len) override {
    writes++;
    if (len > mtuPayload) return false;
    Frame f;
    if (rx_.feed(data, len, f) != RxAssembler::COMPLETE) {
      // dpValue fragments are acked one by one.
      if (len > 3 && (data[3] == MAGIC_FIRST_ENC || data[3] == MAGIC_MIDDLE_ENC)) send(OP_DP_ACK, nullptr, 0, false);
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
    std::vector<Bytes> frames = buildFrames(op, body.data(), body.size(), encrypt, txSeq_);
    for (size_t i = 0; i < frames.size(); i++) queue_.push_back(frames[i]);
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
        authed_ = false;
        uint8_t info[8] = {0x01, 0x00, (uint8_t)(pairingMode ? 6 : 7), 0, 0, 0, 0, 0};
        send(OP_DEVICE_INFO, info, sizeof(info), true);
        break;
      }
      case OP_REQUEST_BOND: {
        uint8_t plain[32];
        int n = aesDecrypt(sessionKey_, MAIN_IV, f.raw.data(), f.raw.size(), plain);
        TEST_ASSERT_EQUAL(8, n);
        TEST_ASSERT_EQUAL_HEX8_ARRAY(BOND_PLAIN, plain, 8);
        uint8_t result[4] = {0, 0, 0, (uint8_t)(pairingMode ? 0 : 10)};
        send(OP_BOND_RESULT, result, 4, true);
        if (pairingMode && keysAtConnect == 0) send(OP_BOND_KEYS, bondKeys_, 64, true);
        if (pairingMode && keysAtConnect != 0) {
          uint8_t note[12] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
          send(OP_CERT, note, sizeof(note), false);
        }
        if (pairingMode) pairingMode = false;
        break;
      }
      case OP_DP_QUERY: {
        uint8_t ok[4] = {0, 0, 0, 0};
        if (f.raw.size() == 16 && memcmp(f.raw.data(), bondKeys_, 16) == 0) {
          handshakesOk++;
          authed_ = true;
          send(OP_BOND_RESULT, ok, 4, true);
        } else if (f.raw.size() == 32 && memcmp(f.raw.data(), bondKeys_ + 32, 32) == 0) {
          send(OP_BOND_RESULT, ok, 4, true);
        } else if ((f.raw.size() == 16 && memcmp(f.raw.data(), bondKeys_ + 16, 16) == 0) ||
                   (f.raw.size() == 16 && memcmp(f.raw.data(), CTRL_C_TOKEN, 16) == 0) ||
                   (f.raw.size() == 16 && memcmp(f.raw.data(), CTRL_D_TOKEN, 16) == 0)) {
          commitTokens++;
          send(OP_ALT_ACK, ok, 4, true);
        } else {
          // getDpState: encrypted JSON key list.
          // Anything else (e.g. unknown tokens) is ignored, like the real light.
          uint8_t plain[64];
          int n = aesDecrypt(sessionKey_, MAIN_IV, f.raw.data(), f.raw.size(), plain);
          if (n <= 0 || plain[0] != '[') {
            uint8_t no[4] = {0, 0, 0, 3};
            if (rejectWrongAuth) send(OP_BOND_RESULT, no, 4, true);
            break;
          }
          std::string st = on ? "{\"d1\":1,\"d2\":0,\"d3\":640,\"d4\":200}" : "{\"d1\":0,\"d2\":0,\"d3\":640,\"d4\":200}";
          Bytes b(st.begin(), st.end());
          b.push_back(0);
          send(OP_DP_STATE, b.data(), b.size(), true);
        }
        break;
      }
      case OP_DP_VALUE: {
        TEST_ASSERT_TRUE(authed_);
        uint8_t plain[512];
        int n = aesDecrypt(sessionKey_, MAIN_IV, f.raw.data(), f.raw.size(), plain);
        TEST_ASSERT_TRUE(n > 0);
        TEST_ASSERT_EQUAL_HEX8(0, plain[n - 1]);  // NUL terminated
        std::string json((const char*)plain);
        dpReceived.push_back(json);
        DpState st;
        if (parseDpJson(json.c_str(), st) && st.power >= 0) on = st.power == 1;
        send(OP_DP_ACK, nullptr, 0, false);
        break;
      }
      default:
        break;
    }
  }

  uint8_t mac_[6];
  uint8_t macKey_[16];
  uint8_t sessionKey_[16] = {0};
  uint8_t bondKeys_[64];
  bool authed_ = false;
  RxAssembler rx_;
  std::deque<Bytes> queue_;
  uint16_t txSeq_ = 0;
  uint32_t now_ = 0;
  uint32_t rnd_ = 0;
};

void test_sim_pair_and_control() {
  SimBulb bulb;
  Session s(bulb);
  uint8_t mac[6];
  parseMac(SIM_MAC, mac);

  // Pair.
  s.begin(mac);
  DeviceInfo info;
  TEST_ASSERT_TRUE(s.discover(&info));
  TEST_ASSERT_EQUAL(6, info.provisioning);
  Credentials creds;
  TEST_ASSERT_EQUAL((int)BondStatus::OK, (int)s.bond(creds));
  TEST_ASSERT_EQUAL_HEX8_ARRAY(bulb.bondKeys(), creds.hs, 16);
  TEST_ASSERT_EQUAL_HEX8_ARRAY(bulb.bondKeys() + 16, creds.auth16, 16);
  TEST_ASSERT_EQUAL_HEX8_ARRAY(bulb.bondKeys() + 32, creds.auth32, 32);
  TEST_ASSERT_EQUAL_HEX8_ARRAY(CTRL_C_TOKEN, creds.ctrlC, 16);
  TEST_ASSERT_EQUAL_HEX8_ARRAY(mac, creds.mac, 6);

  // New connection: control.
  s.begin(mac);
  TEST_ASSERT_TRUE(s.discover());
  TEST_ASSERT_TRUE(s.authenticate(creds));
  TEST_ASSERT_EQUAL(1, bulb.handshakesOk);
  TEST_ASSERT_TRUE(s.sendDp("{\"d1\":1}"));
  s.commit(creds);
  TEST_ASSERT_EQUAL(7, bulb.commitTokens);  // auth16 + 3 x (ctrlC, ctrlD)
  TEST_ASSERT_TRUE(bulb.on);

  std::string state;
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
  uint8_t mac[6];
  parseMac(SIM_MAC, mac);
  s.begin(mac);
  TEST_ASSERT_TRUE(s.discover());
  Credentials creds;
  uint32_t code = 0;
  TEST_ASSERT_EQUAL((int)BondStatus::ALREADY_PAIRED, (int)s.bond(creds, &code));
  TEST_ASSERT_EQUAL(10, code);
}

void test_sim_wrong_keys() {
  SimBulb bulb;
  Session s(bulb);
  uint8_t mac[6];
  parseMac(SIM_MAC, mac);
  s.begin(mac);
  s.discover();
  Credentials wrong;  // all zero tokens
  TEST_ASSERT_FALSE(s.authenticate(wrong));
  TEST_ASSERT_TRUE(s.lastError().size() > 0);
}

static void credsFrom(const KeyCandidate& k, Credentials& c) {
  parseMac(SIM_MAC, c.mac);
  tokensFromBondPayload(k.blob, 64, c);
}

// The light sends its keys only when the link opens (as in a real log), and
// rejects wrong tokens with code 3.
void test_sim_keys_pushed_at_connect() {
  SimBulb bulb;
  bulb.keysAtConnect = 1;
  bulb.rejectWrongAuth = true;
  Session s(bulb);
  uint8_t mac[6];
  parseMac(SIM_MAC, mac);

  bulb.connect();
  s.begin(mac);
  TEST_ASSERT_TRUE(s.discover(nullptr));
  Credentials creds;
  TEST_ASSERT_EQUAL((int)BondStatus::OK, (int)s.bond(creds));
  std::vector<KeyCandidate> c = s.keyCandidates(false);
  TEST_ASSERT_EQUAL(1, (int)c.size());
  TEST_ASSERT_FALSE(c[0].afterBond);
  TEST_ASSERT_EQUAL_HEX8_ARRAY(bulb.bondKeys(), c[0].blob, 64);
  TEST_ASSERT_EQUAL_HEX8_ARRAY(bulb.bondKeys(), creds.hs, 16);

  // Fresh connection: the paired light sends a different 0x2100; the stored keys work.
  bulb.connect();
  s.begin(mac);
  TEST_ASSERT_TRUE(s.discover(nullptr));
  Credentials bad;
  credsFrom(s.keyCandidates(true)[0], bad);
  TEST_ASSERT_EQUAL((int)AuthResult::REJECTED, (int)s.checkAuth(bad));

  bulb.connect();
  s.begin(mac);
  TEST_ASSERT_TRUE(s.discover(nullptr));
  TEST_ASSERT_EQUAL((int)AuthResult::ACCEPTED, (int)s.checkAuth(creds));
  TEST_ASSERT_TRUE(s.sendDp("{\"d1\":1}"));
  TEST_ASSERT_TRUE(bulb.on);
}

// The keys are the decrypted content: the raw copy comes first and is rejected,
// the decrypted copy is accepted.
void test_sim_keys_decrypted_candidate() {
  SimBulb bulb;
  bulb.keysAtConnect = 2;
  bulb.rejectWrongAuth = true;
  Session s(bulb);
  uint8_t mac[6];
  parseMac(SIM_MAC, mac);

  bulb.connect();
  s.begin(mac);
  TEST_ASSERT_TRUE(s.discover(nullptr));
  Credentials creds;
  TEST_ASSERT_EQUAL((int)BondStatus::OK, (int)s.bond(creds));
  std::vector<KeyCandidate> c = s.keyCandidates(false);
  TEST_ASSERT_EQUAL(2, (int)c.size());

  int accepted = -1;
  for (size_t i = 0; i < c.size(); i++) {
    bulb.connect();
    s.begin(mac);
    TEST_ASSERT_TRUE(s.discover(nullptr));
    Credentials k;
    credsFrom(c[i], k);
    AuthResult r = s.checkAuth(k);
    if (r == AuthResult::ACCEPTED) {
      accepted = (int)i;
      break;
    }
    TEST_ASSERT_EQUAL((int)AuthResult::REJECTED, (int)r);
  }
  TEST_ASSERT_EQUAL(1, accepted);
  TEST_ASSERT_EQUAL_HEX8_ARRAY(bulb.bondKeys(), c[1].blob, 64);
}

void test_sim_small_mtu() {
  SimBulb bulb;
  bulb.mtuPayload = 60;  // forces fragments of 50 bytes
  Session s(bulb);
  uint8_t mac[6];
  parseMac(SIM_MAC, mac);
  s.begin(mac);
  s.discover();
  Credentials creds;
  TEST_ASSERT_EQUAL((int)BondStatus::OK, (int)s.bond(creds));
  s.begin(mac);
  s.discover();
  TEST_ASSERT_TRUE(s.authenticate(creds));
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
  RUN_TEST(test_sim_pair_and_control);
  RUN_TEST(test_sim_already_paired);
  RUN_TEST(test_sim_wrong_keys);
  RUN_TEST(test_sim_small_mtu);
  RUN_TEST(test_sim_keys_pushed_at_connect);
  RUN_TEST(test_sim_keys_decrypted_candidate);
  return UNITY_END();
}
