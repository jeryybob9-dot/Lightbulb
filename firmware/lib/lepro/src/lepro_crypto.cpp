#include "lepro_crypto.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

#if (defined(ARDUINO) || defined(ESP_PLATFORM) || defined(LEPRO_FORCE_PSA)) && \
    (defined(LEPRO_FORCE_PSA) || !__has_include(<mbedtls/aes.h>))
// ESP-IDF 6 (Arduino core 4.x): the classic mbedtls AES API is private, use PSA.
#include <psa/crypto.h>
#define LEPRO_USE_PSA 1
#elif defined(ARDUINO) || defined(ESP_PLATFORM)
#include <mbedtls/aes.h>
#define LEPRO_USE_MBEDTLS 1
#else
#include <openssl/evp.h>
#endif

namespace lepro {

const uint8_t SEARCH_IV[16] = {0x2c, 0x7e, 0xef, 0xe2, 0x94, 0x7e, 0x63, 0x5d,
                               0xe0, 0x9c, 0x73, 0xbd, 0x32, 0xed, 0xf3, 0xe3};
const uint8_t MAIN_IV[16] = {0x50, 0xe2, 0x3b, 0x11, 0x1c, 0xc0, 0xae, 0x87,
                             0x31, 0xf5, 0xf3, 0xe7, 0x73, 0xab, 0xc4, 0x76};

static const uint8_t KEY_TEMPLATE_A[8] = {0x34, 0xae, 0xb4, 0x35, 0x22, 0x13, 0x0e, 0xcf};
static const uint8_t KEY_TEMPLATE_B[8] = {0xf4, 0xd2, 0x52, 0x5e, 0x6c, 0x29, 0x0b, 0xf9};

static int hexNibble(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  c = (char)tolower((unsigned char)c);
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  return -1;
}

bool parseMac(const char* str, uint8_t out[6]) {
  if (!str) return false;
  int idx = 0;
  const char* p = str;
  while (idx < 6) {
    int hi = hexNibble(p[0]);
    int lo = hi < 0 ? -1 : hexNibble(p[1]);
    if (hi < 0 || lo < 0) return false;
    out[idx++] = (uint8_t)((hi << 4) | lo);
    p += 2;
    if (idx < 6) {
      if (*p == ':' || *p == '-') p++;
    }
  }
  return *p == '\0';
}

void formatMac(const uint8_t mac[6], char out[18]) {
  snprintf(out, 18, "%02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1], mac[2], mac[3], mac[4],
           mac[5]);
}

void deriveMacKey(const uint8_t mac[6], uint8_t key[16]) {
  memcpy(key, KEY_TEMPLATE_A, 8);
  key[0] = mac[3];
  key[1] = mac[4];
  key[2] = mac[5];
  memcpy(key + 8, KEY_TEMPLATE_B, 8);
}

void deriveSessionKey(const uint8_t macKey[16], uint32_t sessionRand, uint8_t key[16]) {
  memcpy(key, macKey, 16);
  key[3] = (uint8_t)(sessionRand & 0xff);
  key[4] = (uint8_t)((sessionRand >> 8) & 0xff);
  key[5] = (uint8_t)((sessionRand >> 16) & 0xff);
  key[6] = (uint8_t)((sessionRand >> 24) & 0xff);
}

// Raw CBC over whole blocks (len must be a multiple of 16).
static bool cbcRaw(bool encrypt, const uint8_t key[16], const uint8_t iv[16], const uint8_t* in,
                   size_t len, uint8_t* out) {
#if defined(LEPRO_USE_PSA)
  if (psa_crypto_init() != PSA_SUCCESS) return false;
  psa_key_attributes_t attr = PSA_KEY_ATTRIBUTES_INIT;
  psa_set_key_type(&attr, PSA_KEY_TYPE_AES);
  psa_set_key_bits(&attr, 128);
  psa_set_key_usage_flags(&attr, encrypt ? PSA_KEY_USAGE_ENCRYPT : PSA_KEY_USAGE_DECRYPT);
  psa_set_key_algorithm(&attr, PSA_ALG_CBC_NO_PADDING);
  psa_key_id_t keyId = 0;
  psa_status_t st = psa_import_key(&attr, key, 16, &keyId);
  psa_reset_key_attributes(&attr);
  if (st != PSA_SUCCESS) return false;
  // Separate buffers (with a spare block) so in-place calls and any driver
  // that wants room for an extra block are both safe.
  uint8_t* tmpIn = new uint8_t[len];
  uint8_t* tmpOut = new uint8_t[len + 16];
  memcpy(tmpIn, in, len);
  psa_cipher_operation_t op = PSA_CIPHER_OPERATION_INIT;
  size_t outLen = 0;
  size_t finLen = 0;
  st = encrypt ? psa_cipher_encrypt_setup(&op, keyId, PSA_ALG_CBC_NO_PADDING)
               : psa_cipher_decrypt_setup(&op, keyId, PSA_ALG_CBC_NO_PADDING);
  if (st == PSA_SUCCESS) st = psa_cipher_set_iv(&op, iv, 16);
  if (st == PSA_SUCCESS) st = psa_cipher_update(&op, tmpIn, len, tmpOut, len + 16, &outLen);
  if (st == PSA_SUCCESS) st = psa_cipher_finish(&op, tmpOut + outLen, len + 16 - outLen, &finLen);
  if (st != PSA_SUCCESS) psa_cipher_abort(&op);
  psa_destroy_key(keyId);
  bool ok = st == PSA_SUCCESS && outLen + finLen == len;
  if (ok) memcpy(out, tmpOut, len);
  delete[] tmpIn;
  delete[] tmpOut;
  return ok;
#elif defined(LEPRO_USE_MBEDTLS)
  // Work on a private copy so in-place calls are safe with hardware AES too.
  uint8_t* tmp = new uint8_t[len];
  memcpy(tmp, in, len);
  mbedtls_aes_context ctx;
  mbedtls_aes_init(&ctx);
  uint8_t ivCopy[16];
  memcpy(ivCopy, iv, 16);
  int rc = encrypt ? mbedtls_aes_setkey_enc(&ctx, key, 128) : mbedtls_aes_setkey_dec(&ctx, key, 128);
  if (rc == 0) {
    rc = mbedtls_aes_crypt_cbc(&ctx, encrypt ? MBEDTLS_AES_ENCRYPT : MBEDTLS_AES_DECRYPT, len,
                               ivCopy, tmp, out);
  }
  mbedtls_aes_free(&ctx);
  delete[] tmp;
  return rc == 0;
#else
  EVP_CIPHER_CTX* ctx = EVP_CIPHER_CTX_new();
  if (!ctx) return false;
  bool ok = EVP_CipherInit_ex(ctx, EVP_aes_128_cbc(), nullptr, key, iv, encrypt ? 1 : 0) == 1;
  ok = ok && EVP_CIPHER_CTX_set_padding(ctx, 0) == 1;
  int outLen = 0;
  int finLen = 0;
  ok = ok && EVP_CipherUpdate(ctx, out, &outLen, in, (int)len) == 1;
  ok = ok && EVP_CipherFinal_ex(ctx, out + outLen, &finLen) == 1;
  EVP_CIPHER_CTX_free(ctx);
  return ok && (size_t)(outLen + finLen) == len;
#endif
}

size_t aesEncrypt(const uint8_t key[16], const uint8_t iv[16], const uint8_t* in, size_t len,
                  uint8_t* out) {
  size_t padLen = 16 - (len % 16);  // 1..16
  size_t total = len + padLen;
  if (len) memmove(out, in, len);
  memset(out + len, (int)padLen, padLen);
  if (!cbcRaw(true, key, iv, out, total, out)) return 0;
  return total;
}

int aesDecrypt(const uint8_t key[16], const uint8_t iv[16], const uint8_t* in, size_t len,
               uint8_t* out) {
  if (len == 0 || (len % 16) != 0) return -1;
  if (!cbcRaw(false, key, iv, in, len, out)) return -1;
  uint8_t pad = out[len - 1];
  if (pad < 1 || pad > 16 || pad > len) return -1;
  for (size_t i = len - pad; i < len; i++) {
    if (out[i] != pad) return -1;
  }
  return (int)(len - pad);
}

static void putLe32(uint8_t* p, uint32_t v) {
  p[0] = (uint8_t)(v & 0xff);
  p[1] = (uint8_t)((v >> 8) & 0xff);
  p[2] = (uint8_t)((v >> 16) & 0xff);
  p[3] = (uint8_t)((v >> 24) & 0xff);
}

void buildHelloPlain(uint32_t ctx0, uint32_t sessionRand, uint32_t timestamp, uint8_t out[16]) {
  out[0] = 0x5a;
  out[1] = 0x5a;
  out[2] = 0xa5;
  out[3] = 0xa5;
  putLe32(out + 4, ctx0);
  putLe32(out + 8, sessionRand);
  putLe32(out + 12, timestamp);
}

}  // namespace lepro
