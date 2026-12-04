#include "lepro_protocol.h"

#include <string.h>

#include "lepro_crypto.h"

namespace lepro {

const char* SERVICE_UUID = "1e2aa501-7292-4263-a8f1-be907f039a1f";
const char* CMD_CHAR_UUID = "1e2aa502-7292-4263-a8f1-be907f039a1f";
const char* RSP_CHAR_UUID = "1e2aa503-7292-4263-a8f1-be907f039a1f";

const uint8_t CTRL_C_TOKEN[16] = {0xe0, 0x78, 0x8f, 0x86, 0x2b, 0xc1, 0x40, 0xb6,
                                  0x6d, 0xb4, 0x76, 0x49, 0x25, 0x98, 0x58, 0xc9};
const uint8_t CTRL_D_TOKEN[16] = {0xf1, 0xfd, 0x84, 0x6e, 0x7c, 0x04, 0x79, 0x35,
                                  0xd8, 0x06, 0xdb, 0xab, 0x5d, 0xf9, 0x09, 0x39};
const uint8_t LIGHT_ACK[16] = {0xa3, 0xa2, 0x78, 0x17, 0xfb, 0x8b, 0x86, 0x6a,
                               0xf0, 0x77, 0xdb, 0x02, 0x35, 0x06, 0x03, 0xf0};
const uint8_t BOND_PLAIN[8] = {0x5a, 0x5a, 0xa5, 0xa5, 0x00, 0x00, 0x00, 0x00};

uint16_t crc16(const uint8_t* data, size_t len) {
  uint16_t crc = 0;
  for (size_t i = 0; i < len; i++) {
    crc ^= data[i];
    for (int b = 0; b < 8; b++) {
      crc = (crc & 1) ? (uint16_t)((crc >> 1) ^ 0xA001) : (uint16_t)(crc >> 1);
    }
  }
  return crc;
}

static Bytes makeFrame(uint8_t magic, uint16_t seq, uint16_t field67, const uint8_t* chunk,
                       size_t chunkLen, bool fragment) {
  Bytes f(FRAME_HEADER + chunkLen);
  f[2] = 0x5A;
  f[3] = magic;
  f[4] = (uint8_t)(seq >> 8);
  f[5] = (uint8_t)(seq & 0xff);
  f[6] = (uint8_t)(field67 >> 8);
  f[7] = (uint8_t)(field67 & 0xff);
  if (fragment) {
    f[8] = 0;
    f[9] = (uint8_t)chunkLen;
  } else {
    f[8] = (uint8_t)(chunkLen >> 8);
    f[9] = (uint8_t)(chunkLen & 0xff);
  }
  if (chunkLen) memcpy(&f[FRAME_HEADER], chunk, chunkLen);
  uint16_t crc = crc16(&f[2], f.size() - 2);
  f[0] = (uint8_t)(crc >> 8);
  f[1] = (uint8_t)(crc & 0xff);
  return f;
}

std::vector<Bytes> buildFrames(uint16_t opcode, const uint8_t* payload, size_t len,
                               bool markEncrypted, uint16_t& seq, size_t maxChunk) {
  std::vector<Bytes> out;
  if (maxChunk == 0) maxChunk = DEFAULT_MAX_CHUNK;
  if (maxChunk > 255) maxChunk = 255;  // fragment length is a single byte
  if (len <= maxChunk) {
    out.push_back(makeFrame(markEncrypted ? MAGIC_SINGLE_ENC : MAGIC_SINGLE, seq++, opcode, payload,
                            len, false));
    return out;
  }
  size_t offset = 0;
  bool first = true;
  while (offset < len) {
    size_t chunk = len - offset;
    if (chunk > maxChunk) chunk = maxChunk;
    bool last = offset + chunk >= len;
    uint8_t magic;
    uint16_t field67;
    if (first) {
      magic = markEncrypted ? MAGIC_FIRST_ENC : MAGIC_FIRST;
      field67 = (uint16_t)len;
    } else if (last) {
      magic = MAGIC_LAST;
      field67 = opcode;
    } else {
      magic = markEncrypted ? MAGIC_MIDDLE_ENC : MAGIC_MIDDLE;
      field67 = 0;
    }
    out.push_back(makeFrame(magic, seq++, field67, payload + offset, chunk, true));
    offset += chunk;
    first = false;
  }
  return out;
}

bool isEncryptedOpcode(uint16_t op) {
  switch (op) {
    case 0x1001:
    case 0x1003:
    case 0xAAAA:
    case 0x1103:
    case 0x1005:
    case 0x1007:
    case 0x1009:
    case 0x100B:
    case 0x1011:
    case 0x1013:
    case 0x1051:
    case 0x2000:
    case 0x2100:
      return true;
    default:
      return false;
  }
}

void RxAssembler::reset() {
  buf_.clear();
  total_ = 0;
  active_ = false;
}

RxAssembler::Result RxAssembler::feed(const uint8_t* data, size_t len, Frame& out) {
  if (len < FRAME_HEADER || data[2] != 0x5A) return DROPPED;
  uint16_t crc = (uint16_t)((data[0] << 8) | data[1]);
  if (crc16(data + 2, len - 2) != crc) return DROPPED;

  uint8_t magic = data[3];
  uint16_t seq = (uint16_t)((data[4] << 8) | data[5]);
  uint16_t f67 = (uint16_t)((data[6] << 8) | data[7]);
  bool isFragment = magic == MAGIC_FIRST || magic == MAGIC_MIDDLE || magic == MAGIC_LAST ||
                    magic == MAGIC_FIRST_ENC || magic == MAGIC_MIDDLE_ENC;

  if (isFragment) {
    size_t chunk = data[9];
    if (FRAME_HEADER + chunk > len) return DROPPED;
    const uint8_t* body = data + FRAME_HEADER;
    if (magic == MAGIC_FIRST || magic == MAGIC_FIRST_ENC) {
      buf_.assign(body, body + chunk);
      total_ = f67;
      firstSeq_ = seq;
      active_ = true;
      return NEED_MORE;
    }
    if (!active_) return DROPPED;
    buf_.insert(buf_.end(), body, body + chunk);
    if (magic != MAGIC_LAST) {
      if (buf_.size() > total_) {
        reset();
        return DROPPED;
      }
      return NEED_MORE;
    }
    bool ok = buf_.size() == total_;
    if (ok) {
      out.opcode = f67;
      out.seq = firstSeq_;
      out.magic = magic;
      out.raw = buf_;
      out.payload = buf_;
      out.decrypted = false;
    }
    reset();
    return ok ? COMPLETE : DROPPED;
  }

  size_t plen = data[8] == 0 ? data[9] : (size_t)((data[8] << 8) | data[9]);
  if (FRAME_HEADER + plen > len) return DROPPED;
  out.opcode = f67;
  out.seq = seq;
  out.magic = magic;
  out.raw.assign(data + FRAME_HEADER, data + FRAME_HEADER + plen);
  out.payload = out.raw;
  out.decrypted = false;
  return COMPLETE;
}

void decryptFrame(Frame& frame, const uint8_t sessionKey[16]) {
  frame.payload = frame.raw;
  frame.decrypted = false;
  if (!isEncryptedOpcode(frame.opcode)) return;
  if (frame.raw.empty() || frame.raw.size() % 16 != 0) return;
  Bytes plain(frame.raw.size());
  int n = aesDecrypt(sessionKey, MAIN_IV, frame.raw.data(), frame.raw.size(), plain.data());
  if (n < 0) return;
  plain.resize((size_t)n);
  frame.payload = plain;
  frame.decrypted = true;
}

std::string toHex(const uint8_t* data, size_t len) {
  static const char* digits = "0123456789abcdef";
  std::string s;
  s.reserve(len * 2);
  for (size_t i = 0; i < len; i++) {
    s.push_back(digits[data[i] >> 4]);
    s.push_back(digits[data[i] & 0xf]);
  }
  return s;
}

static int nib(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

bool fromHex(const char* hex, uint8_t* out, size_t outLen) {
  if (!hex || strlen(hex) != outLen * 2) return false;
  for (size_t i = 0; i < outLen; i++) {
    int hi = nib(hex[2 * i]);
    int lo = nib(hex[2 * i + 1]);
    if (hi < 0 || lo < 0) return false;
    out[i] = (uint8_t)((hi << 4) | lo);
  }
  return true;
}

}  // namespace lepro
