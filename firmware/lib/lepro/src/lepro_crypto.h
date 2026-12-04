// Lepro BLE crypto helpers: key derivation and AES-128-CBC with PKCS#7 padding.
//
// Protocol notes (from the community reverse-engineering in lucavb/lepro-local,
// verified here against a captured "hello" packet):
//   * The base key is derived from the bulb's MAC address.
//   * Each connection picks a random 32-bit "session_rand" that is sent to the
//     bulb inside the hello; the session key is the MAC key with bytes 3..6
//     replaced by session_rand (little endian).
//   * The hello uses SEARCH_IV, everything else uses MAIN_IV.
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace lepro {

extern const uint8_t SEARCH_IV[16];
extern const uint8_t MAIN_IV[16];

// Parses "AA:BB:CC:DD:EE:FF" (or with '-' separators, any case) in printed order.
bool parseMac(const char* str, uint8_t out[6]);

// Formats a MAC as upper-case "AA:BB:CC:DD:EE:FF". out must hold 18 bytes.
void formatMac(const uint8_t mac[6], char out[18]);

// Key used for the hello: [mac3 mac4 mac5] + 0x3522130ecf + f4d2525e6c290bf9.
void deriveMacKey(const uint8_t mac[6], uint8_t key[16]);

// Session key: MAC key with bytes 3..6 replaced by little-endian session_rand.
void deriveSessionKey(const uint8_t macKey[16], uint32_t sessionRand, uint8_t key[16]);

// Encrypts `len` bytes with PKCS#7 padding (always adds 1..16 bytes).
// `out` must have room for len + 16 bytes. Returns the ciphertext length.
size_t aesEncrypt(const uint8_t key[16], const uint8_t iv[16], const uint8_t* in, size_t len,
                  uint8_t* out);

// Decrypts and strips PKCS#7 padding. `out` must have room for `len` bytes.
// Returns the plaintext length, or -1 if `len` is not a non-zero multiple of
// 16 or the padding is invalid.
int aesDecrypt(const uint8_t key[16], const uint8_t iv[16], const uint8_t* in, size_t len,
               uint8_t* out);

// 16-byte hello plaintext: 5a5aa5a5 | LE32 ctx0 | LE32 ctx1 (session_rand) | LE32 timestamp.
void buildHelloPlain(uint32_t ctx0, uint32_t sessionRand, uint32_t timestamp, uint8_t out[16]);

}  // namespace lepro
