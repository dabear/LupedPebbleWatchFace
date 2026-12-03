// SHA-256, HMAC-SHA256 and the signed-bolus MAC (PROTOCOL.md, Signed boluses).
//
// Port of main.js.in's sha256/hmacKey/hmacSha256/hexBytes/bytesHex/bolusMac.
// The bits are identical: C's uint32_t wraps where the JS uses Int32Array and
// `| 0`. Portable C99: nothing here needs Pebble OS, the heap or float printf.

#ifndef LUPED_SHA256_H
#define LUPED_SHA256_H

#include <stddef.h>
#include <stdint.h>

#define SHA256_DIGEST_SIZE 32
#define SHA256_BLOCK_SIZE 64
#define BOLUS_MAC_HEX_SIZE 33 /* 32 hex chars + NUL */

// HMAC's two padded key blocks, prepared once per key.
typedef struct {
  uint8_t inner[SHA256_BLOCK_SIZE];
  uint8_t outer[SHA256_BLOCK_SIZE];
} HmacKey;

// SHA-256 of `len` bytes at `data` (either may be NULL or 0 for the empty
// input). Hashes block by block: no buffer proportional to `len`.
void sha256(const uint8_t *data, size_t len, uint8_t out[SHA256_DIGEST_SIZE]);

// Prepares the HMAC key blocks. Keys longer than one block are hashed first.
void hmac_key(HmacKey *key, const uint8_t *keybytes, size_t keylen);

// HMAC-SHA256 of `msg` (either may be NULL or 0 for the empty message).
void hmac_sha256(const HmacKey *key, const uint8_t *msg, size_t len,
                 uint8_t out[SHA256_DIGEST_SIZE]);

// Like JS hexBytes: strlen(hex) / 2 bytes, each pair parsed like
// parseInt(pair, 16) and truncated to 8 bits (no valid digit pair gives 0).
// Stops after `max` bytes. Returns the number of bytes written.
size_t hex_to_bytes(const char *hex, uint8_t *out, size_t max);

// The MAC the phone expects: the first 16 bytes of HMAC-SHA256 over the
// NUL-terminated `canonical` (each char's low 8 bits, like asciiBytes), as 32
// lowercase hex chars and a NUL. (A canonical request is plain ASCII, so it
// never contains a NUL; hmac_sha256 takes a length for anything else.)
void bolus_mac(const HmacKey *key, const char *canonical,
               char out_hex[BOLUS_MAC_HEX_SIZE]);

#endif
