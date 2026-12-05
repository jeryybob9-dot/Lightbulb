// One BLE connection to a Lepro light, independent of the BLE stack.
//
//   session.begin(mac);                 // after connecting + subscribing
//   session.discover(&info);            // encrypted hello, sets the session key
//   session.queryState(json);           // optional
//   session.sendDp("{\"d1\":1}");       // any number of commands
// session.bond() is the real pairing request (0x1002). A light only accepts it
// in pairing mode; it then asks for Wi-Fi details, which the bridge doesn't send.
// A Lepro B1 bulb set up in the Lepro app answers state queries without it.
//
// There are no per-bulb keys: everything is AES encrypted with a key derived
// from the bulb's MAC address and a random number chosen in the hello. (The
// "tokens" lepro-local stores are such messages recorded from one app session:
// the pairing message and some state queries - see test_main.cpp.)
#pragma once
#include <stdint.h>

#include <string>
#include <vector>

#include "lepro_protocol.h"

namespace lepro {

// The bulb a bridge is paired with. Only the MAC is used; the token fields are
// kept so older saved pairings still load.
struct Credentials {
  uint8_t mac[6] = {0};
  uint8_t hs[16] = {0};
  uint8_t auth16[16] = {0};
  uint8_t auth32[32] = {0};
  uint8_t ctrlC[16] = {0};
  uint8_t ctrlD[16] = {0};
};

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
  uint32_t bondWaitMs = 5000;       // wait for the pairing answer
  uint32_t afterBondMs = 600;       // collect the notifications that follow it
  size_t maxChunk = DEFAULT_MAX_CHUNK;
};

struct DeviceInfo {
  bool received = false;
  int provisioning = -1;  // 6 = waiting to be added, 7 = provisioned
  Bytes payload;
};

enum class BondStatus { OK, NO_ANSWER, ALREADY_PAIRED, REJECTED, LINK_ERROR };
const char* bondStatusText(BondStatus s);

class Session {
 public:
  explicit Session(Transport& t, LogFn log = nullptr);

  SessionConfig& config() { return cfg_; }

  // Starts a new connection: resets sequence numbers and keys.
  void begin(const uint8_t mac[6]);
  // Sends the encrypted hello. Returns true if the light answered.
  bool discover(DeviceInfo* info = nullptr);
  // Sends the pairing request (0x1002). A light in pairing mode accepts it
  // (result 0); otherwise it answers 10.
  BondStatus bond(uint32_t* resultCode = nullptr);
  // Logs what the light sends unasked (pairing diagnostics).
  void setVerbose(bool v) { verbose_ = v; }
  // Sends one encrypted data-point JSON and waits for every ack. If none comes,
  // sends it again with the other header variant and remembers the one that
  // was acknowledged.
  bool sendDp(const std::string& json);
  // One attempt with a given header variant (0x54 "encrypted" if flagged, else
  // 0x50), optionally without waiting for acks.
  bool sendDpWith(const std::string& json, bool flagged, bool waitAck);
  bool dpFlagged() const { return dpFlagged_; }
  void setDpFlagged(bool f) { dpFlagged_ = f; }
  // Asks for the current state; returns the JSON answer (best effort). Tries
  // both header variants and remembers the one that works.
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
  bool verbose_ = false;
  bool queryFlagged_ = false;  // send state queries marked "encrypted" (0x54)
  bool dpFlagged_ = true;      // send commands marked "encrypted" (0x54)
  bool noAck_ = false;         // the last command timed out waiting for an ack
  bool queryOnce(bool flagged, std::string& json);
  std::string err_;
  void logHex(const char* what, const Bytes& data, size_t maxBytes = 96);
};

}  // namespace lepro
