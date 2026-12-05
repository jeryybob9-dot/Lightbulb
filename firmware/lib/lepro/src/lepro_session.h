// One BLE connection to a Lepro light, independent of the BLE stack.
//
// Typical use:
//   session.begin(mac);                 // after connecting + subscribing
//   session.discover(&info);            // encrypted hello, sets session key
//   session.bond(creds)                 // first time only: harvest tokens
//   session.authenticate(creds);        // every connection
//   session.sendDp("{\"d1\":1}");       // any number of commands ...
//   session.commit(creds);              // ... each followed by a commit
#pragma once

#include <stdint.h>

#include <string>
#include <vector>

#include "lepro_protocol.h"

namespace lepro {

// Everything needed to control one paired bulb.
struct Credentials {
  uint8_t mac[6] = {0};
  uint8_t hs[16] = {0};
  uint8_t auth16[16] = {0};
  uint8_t auth32[32] = {0};
  uint8_t ctrlC[16] = {0};
  uint8_t ctrlD[16] = {0};
};

// Splits the 64-byte 0x2100 bond payload into tokens (ctrl C/D are static).
bool tokensFromBondPayload(const uint8_t* payload, size_t len, Credentials& out);

// What the session needs from the BLE stack.
class Transport {
 public:
  virtual ~Transport() {}
  // Write one frame to the command characteristic (write without response).
  virtual bool write(const uint8_t* data, size_t len) = 0;
  // Next raw notification from the response characteristic, or false on timeout.
  virtual bool receive(Bytes& out, uint32_t timeoutMs) = 0;
  virtual void sleepMs(uint32_t ms) = 0;
  virtual uint32_t nowMs() = 0;
  // Largest write the link allows (ATT MTU - 3).
  virtual size_t maxWriteLen() = 0;
  virtual uint32_t unixTime() = 0;
  virtual uint32_t random32() = 0;
};

typedef void (*LogFn)(const char* msg);

struct SessionConfig {
  uint32_t sendDelayMs = 400;       // pause after every write (the app's pacing)
  uint32_t notifyTimeoutMs = 2500;  // wait for a dpValue ack
  uint32_t discoveryWaitMs = 1500;  // wait for the hello answer
  uint32_t authWaitMs = 5000;       // wait for the handshake answer
  uint32_t bondWaitMs = 4000;       // collect frames after a bond
  uint32_t commitWaitMs = 1000;     // wait per commit token
  uint8_t commitRounds = 3;         // CTRL_C / CTRL_D rounds per commit
  size_t maxChunk = DEFAULT_MAX_CHUNK;
};

struct DeviceInfo {
  bool received = false;
  int provisioning = -1;  // 6 = waiting to be added, 7 = provisioned
  Bytes payload;
};

enum class BondStatus { OK, NO_ANSWER, ALREADY_PAIRED, REJECTED, NO_KEYS, LINK_ERROR };
const char* bondStatusText(BondStatus s);

// A possible 64-byte key set (hs + auth16 + auth32) seen in a 0x2100 notification.
// Lights differ in when they send it (right after pairing, or as soon as a client
// connects) and whether it is used as sent or decrypted, so the bridge collects
// every candidate and keeps the one the light accepts.
struct KeyCandidate {
  uint8_t blob[64];
  std::string source;
  bool afterBond = false;  // sent after the pairing request (vs. when the link opened)
};

// How the light answered the handshake tokens.
enum class AuthResult { ACCEPTED, REJECTED, NO_ANSWER, LINK_ERROR };

class Session {
 public:
  explicit Session(Transport& t, LogFn log = nullptr);

  SessionConfig& config() { return cfg_; }

  // Starts a new connection: resets sequence numbers and keys.
  void begin(const uint8_t mac[6]);
  // Sends the encrypted hello. Returns true if the light answered.
  bool discover(DeviceInfo* info = nullptr);
  // Pairs with the light (must be in pairing mode) and fills `out` with the most
  // likely key set (see keyCandidates() for the others).
  BondStatus bond(Credentials& out, uint32_t* resultCode = nullptr);
  // Every key set seen on this connection, most likely first. preferDecrypted
  // orders a connect-time 0x2100 as decrypted-before-raw.
  std::vector<KeyCandidate> keyCandidates(bool preferDecrypted) const;
  // Sends the per-bulb handshake tokens and reports how the light answered.
  AuthResult checkAuth(const Credentials& c);
  // Same, as a bool (false also when the light rejects the tokens).
  bool authenticate(const Credentials& c);
  // Logs the contents of key/certificate notifications (pairing diagnostics).
  void setVerbose(bool v) { verbose_ = v; }
  // Sends one encrypted data-point JSON and waits for every ack.
  bool sendDp(const std::string& json);
  // The token sequence the app sends after each command.
  void commit(const Credentials& c);
  // Asks for the current state; returns the JSON answer (best effort).
  bool queryState(std::string& json);

  const std::string& lastError() const { return err_; }
  uint32_t sessionRand() const { return sessionRand_; }

 private:
  bool sendMessage(uint16_t opcode, const uint8_t* payload, size_t len, bool markEncrypted,
                   bool waitAckEach);
  bool waitFor(const uint16_t* ops, size_t nOps, uint32_t timeoutMs, Frame* out);
  void drain(uint32_t ms);
  bool pollOnce(uint32_t timeoutMs, Frame& out);
  void logf(const char* fmt, ...);

  Transport& t_;
  LogFn log_;
  SessionConfig cfg_;
  RxAssembler rx_;
  uint8_t mac_[6] = {0};
  uint8_t macKey_[16] = {0};
  uint8_t sessionKey_[16] = {0};
  uint32_t sessionRand_ = 0;
  uint16_t seq_ = 0;
  bool recording_ = false;
  std::vector<Frame> recorded_;
  struct KeyFrame {
    Frame frame;
    bool afterBond;
  };
  std::vector<KeyFrame> keyFrames_;  // 0x2100 notifications on this connection
  bool bondAccepted_ = false;
  bool verbose_ = false;
  std::string err_;
  void logHex(const char* what, const Bytes& data, size_t maxBytes = 96);
};

}  // namespace lepro
