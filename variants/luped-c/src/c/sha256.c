#include "sha256.h"

#include <string.h>

// Fractional parts of the cube roots of the first 64 primes, and of the square
// roots of the first 8: SHA-256's round constants and initial state.
static const uint32_t K[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
static const uint32_t H0[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                               0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};

typedef struct {
  uint32_t h[8];      // running state
  uint8_t block[64];  // partial block
  size_t used;        // bytes held in `block`
  uint64_t total;     // bytes fed so far, padding included
} Sha256;

static uint32_t ror(uint32_t x, unsigned n) { return (x >> n) | (x << (32u - n)); }

// The compression function over one full 64-byte block.
static void compress(uint32_t *h, const uint8_t *p) {
  uint32_t w[64], v[8], t1, t2;
  unsigned i, j;
  for (i = 0; i < 16; i++)
    w[i] = ((uint32_t)p[4 * i] << 24) | ((uint32_t)p[4 * i + 1] << 16) |
           ((uint32_t)p[4 * i + 2] << 8) | p[4 * i + 3];
  for (i = 16; i < 64; i++) {
    uint32_t x = w[i - 15], y = w[i - 2];
    w[i] = w[i - 16] + (ror(x, 7) ^ ror(x, 18) ^ (x >> 3)) + w[i - 7] +
           (ror(y, 17) ^ ror(y, 19) ^ (y >> 10));
  }
  memcpy(v, h, sizeof v);
  for (i = 0; i < 64; i++) {
    t1 = v[7] + (ror(v[4], 6) ^ ror(v[4], 11) ^ ror(v[4], 25)) +
         ((v[4] & v[5]) ^ (~v[4] & v[6])) + K[i] + w[i];
    t2 = (ror(v[0], 2) ^ ror(v[0], 13) ^ ror(v[0], 22)) +
         ((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]));
    for (j = 7; j > 0; j--) v[j] = v[j - 1];
    v[4] += t1;
    v[0] = t1 + t2;
  }
  for (i = 0; i < 8; i++) h[i] += v[i];
}

static void sha_begin(Sha256 *s) {
  memcpy(s->h, H0, sizeof s->h);
  s->used = 0;
  s->total = 0;
}

static void sha_feed(Sha256 *s, const uint8_t *data, size_t len) {
  if (len == 0) return; // never reads `data`, which may be NULL
  s->total += len;
  while (len > 0) {
    size_t n = 64 - s->used;
    if (n > len) n = len;
    memcpy(s->block + s->used, data, n);
    s->used += n;
    data += n;
    len -= n;
    if (s->used == 64) {
      compress(s->h, s->block);
      s->used = 0;
    }
  }
}

static void sha_end(Sha256 *s, uint8_t out[SHA256_DIGEST_SIZE]) {
  // Length before padding, in bits, big-endian in the last 8 bytes.
  uint64_t bits = s->total * 8;
  uint8_t byte = 0x80;
  unsigned i;
  sha_feed(s, &byte, 1);
  // Zero padding to 56 mod 64, so the length always fits in the final block.
  byte = 0;
  while (s->used != 56) sha_feed(s, &byte, 1);
  for (i = 0; i < 8; i++) {
    byte = (uint8_t)(bits >> (56 - 8 * i));
    sha_feed(s, &byte, 1);
  }
  for (i = 0; i < SHA256_DIGEST_SIZE; i++)
    out[i] = (uint8_t)(s->h[i >> 2] >> (24 - 8 * (i & 3)));
}

void sha256(const uint8_t *data, size_t len, uint8_t out[SHA256_DIGEST_SIZE]) {
  Sha256 s;
  sha_begin(&s);
  sha_feed(&s, data, len);
  sha_end(&s, out);
}

void hmac_key(HmacKey *key, const uint8_t *keybytes, size_t keylen) {
  uint8_t hashed[SHA256_DIGEST_SIZE];
  unsigned i;
  // Keys longer than one block are hashed first, as HMAC requires.
  if (keylen > SHA256_BLOCK_SIZE) {
    sha256(keybytes, keylen, hashed);
    keybytes = hashed;
    keylen = sizeof hashed;
  }
  for (i = 0; i < SHA256_BLOCK_SIZE; i++) {
    uint8_t byte = i < keylen ? keybytes[i] : 0; // shorter keys pad with zeros
    key->inner[i] = byte ^ 0x36;
    key->outer[i] = byte ^ 0x5c;
  }
}

// The inner hash starts with the key's inner block; its digest then goes
// through the outer hash.
static void hmac_begin(Sha256 *s, const HmacKey *key) {
  sha_begin(s);
  sha_feed(s, key->inner, SHA256_BLOCK_SIZE);
}

static void hmac_end(Sha256 *s, const HmacKey *key, uint8_t out[SHA256_DIGEST_SIZE]) {
  uint8_t inner[SHA256_DIGEST_SIZE];
  sha_end(s, inner);
  sha_begin(s);
  sha_feed(s, key->outer, SHA256_BLOCK_SIZE);
  sha_feed(s, inner, sizeof inner);
  sha_end(s, out);
}

void hmac_sha256(const HmacKey *key, const uint8_t *msg, size_t len,
                 uint8_t out[SHA256_DIGEST_SIZE]) {
  Sha256 s;
  hmac_begin(&s, key);
  sha_feed(&s, msg, len);
  hmac_end(&s, key, out);
}

static int hex_digit(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

// What parseInt(pair, 16) gives for a one- or two-character string, as a
// byte: leading whitespace and a sign are allowed, parsing stops at the first
// character that is not a digit, and no digits at all is NaN, which is 0.
// (Only the low 8 bits are kept, as a Uint8Array does.)
static uint8_t hex_pair(const char *p) {
  unsigned i = 0;
  int negative = 0;
  unsigned value = 0;
  while (p[i] == ' ' || p[i] == '\t' || p[i] == '\n' || p[i] == '\r' || p[i] == '\f' ||
         p[i] == '\v')
    i++;
  if (p[i] == '+' || p[i] == '-') {
    negative = p[i] == '-';
    i++;
  }
  // At most the two characters of the pair, as hex.substr(2 * i, 2) gives.
  for (; i < 2 && p[i] != '\0'; i++) {
    int digit = hex_digit(p[i]);
    if (digit < 0) break;
    value = (value * 16 + (unsigned)digit) & 0xff;
  }
  return (uint8_t)(negative ? 0u - value : value);
}

size_t hex_to_bytes(const char *hex, uint8_t *out, size_t max) {
  size_t n = strlen(hex) >> 1;
  size_t i;
  if (n > max) n = max;
  for (i = 0; i < n; i++) out[i] = hex_pair(hex + 2 * i);
  return n;
}

void bolus_mac(const HmacKey *key, const char *canonical,
               char out_hex[BOLUS_MAC_HEX_SIZE]) {
  // asciiBytes takes each char's code as a byte; the mask keeps a signed char
  // above 127 at what JS's charCodeAt gives. The message is converted one
  // block at a time, so no buffer grows with its length.
  uint8_t buf[SHA256_BLOCK_SIZE];
  uint8_t mac[SHA256_DIGEST_SIZE];
  size_t len = strlen(canonical);
  size_t pos = 0;
  unsigned i;
  Sha256 s;
  hmac_begin(&s, key);
  while (pos < len) {
    size_t n = len - pos < sizeof buf ? len - pos : sizeof buf;
    for (i = 0; i < n; i++) buf[i] = (uint8_t)canonical[pos + i];
    sha_feed(&s, buf, n);
    pos += n;
  }
  hmac_end(&s, key, mac);
  // bytesHex: lowercase, in one string.
  for (i = 0; i < BOLUS_MAC_HEX_SIZE - 1; i++) {
    unsigned nibble = (i & 1) ? (mac[i >> 1] & 15) : (mac[i >> 1] >> 4);
    out_hex[i] = (char)(nibble < 10 ? '0' + nibble : 'a' + nibble - 10);
  }
  out_hex[BOLUS_MAC_HEX_SIZE - 1] = '\0';
}
