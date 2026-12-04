// Lepro BLE frame format.
//
// Every BLE write / notification is one frame:
//   [0..1]  CRC-16/ARC (big endian) over bytes [2..end]
//   [2]     0x5A
//   [3]     magic: 0x50 single, 0x54 single+encrypted,
//                  0x51/0xD1 first fragment, 0x52/0xD2 middle, 0x53 last
//   [4..5]  sequence number (big endian), +1 for every frame we send
//   [6..7]  opcode (big endian). First fragment: total payload length.
//           Middle fragment: 0. Last fragment: the real opcode.
//   [8..9]  payload length (big endian; fragments: byte 9 = chunk length)
//   [10..]  payload
#pragma once

#include <stddef.h>
#include <stdint.h>

#include <string>
#include <vector>

namespace lepro {

typedef std::vector<uint8_t> Bytes;

// GATT layout.
extern const char* SERVICE_UUID;
extern const char* CMD_CHAR_UUID;  // write without response (phone -> bulb)
extern const char* RSP_CHAR_UUID;  // notify (bulb -> phone)

enum : uint16_t {
  OP_SEARCH = 0x1000,        // hello / searchDeviceInfo
  OP_DEVICE_INFO = 0x1001,   // hello answer
  OP_REQUEST_BOND = 0x1002,  // requestBond
  OP_BOND_RESULT = 0x1003,   // bond / auth answer
  OP_DP_VALUE = 0x1100,      // set data points (encrypted JSON)
  OP_DP_ACK = 0x1101,        // ack for every dpValue packet
  OP_DP_QUERY = 0x1102,      // raw auth tokens and getDpState
  OP_DP_STATE = 0x1103,      // encrypted answer (state JSON / auth)
  OP_ALT_ACK = 0xAAAA,       // alternative auth / bond answer
  OP_CERT = 0x2000,          // optional certificate push after hello
  OP_BOND_KEYS = 0x2100,     // 64 bytes of per-bulb tokens pushed after bonding
};

enum : uint8_t {
  MAGIC_SINGLE = 0x50,
  MAGIC_SINGLE_ENC = 0x54,
  MAGIC_FIRST = 0x51,
  MAGIC_MIDDLE = 0x52,
  MAGIC_LAST = 0x53,
  MAGIC_FIRST_ENC = 0xD1,
  MAGIC_MIDDLE_ENC = 0xD2,
};

static const size_t FRAME_HEADER = 10;
static const size_t DEFAULT_MAX_CHUNK = 128;

// Static control tokens (same for every bulb) and the "light ack" answer.
extern const uint8_t CTRL_C_TOKEN[16];
extern const uint8_t CTRL_D_TOKEN[16];
extern const uint8_t LIGHT_ACK[16];
extern const uint8_t BOND_PLAIN[8];

// CRC-16/ARC (reflected poly 0xA001, init 0).
uint16_t crc16(const uint8_t* data, size_t len);

// Builds the frame(s) for one message. `markEncrypted` only selects the magic
// byte (0x54/0xD1/0xD2 instead of 0x50/0x51/0x52); encrypt the payload first.
// `seq` is advanced by one per frame.
std::vector<Bytes> buildFrames(uint16_t opcode, const uint8_t* payload, size_t len,
                               bool markEncrypted, uint16_t& seq,
                               size_t maxChunk = DEFAULT_MAX_CHUNK);

// True if a received payload with this opcode is AES encrypted.
bool isEncryptedOpcode(uint16_t opcode);

struct Frame {
  uint16_t opcode = 0;
  uint16_t seq = 0;
  uint8_t magic = 0;
  Bytes raw;         // payload as received (reassembled)
  Bytes payload;     // decrypted payload if decryption succeeded, else == raw
  bool decrypted = false;
};

// Reassembles notifications into frames.
class RxAssembler {
 public:
  enum Result { NEED_MORE, COMPLETE, DROPPED };
  Result feed(const uint8_t* data, size_t len, Frame& out);
  void reset();

 private:
  Bytes buf_;
  uint16_t total_ = 0;
  uint16_t firstSeq_ = 0;
  bool active_ = false;
};

// Decrypts frame.raw into frame.payload with the session key if the opcode
// carries ciphertext and the padding checks out.
void decryptFrame(Frame& frame, const uint8_t sessionKey[16]);

std::string toHex(const uint8_t* data, size_t len);
bool fromHex(const char* hex, uint8_t* out, size_t outLen);

}  // namespace lepro
