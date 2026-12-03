// Host test for variants/luped-c/src/c/sha256.c.
//
// Every golden in scripts/goldens/signing-vectors.json is checked: the full
// HMAC-SHA256 digest against the recorded MAC's 32 hex chars, and bolus_mac
// for the vectors whose message has no NUL (a C string ends at the first one;
// hmac_sha256 takes a length, so those vectors are still covered). The rest are
// known answers from FIPS 180 and RFC 4231, and hex_to_bytes against what
// JS parseInt(pair, 16) gives for odd input.
//
// Usage: test_sha256 [path/to/signing-vectors.json]

#include "sha256.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures = 0;

static void fail(const char *what, const char *got, const char *want) {
  failures++;
  printf("FAIL %s: got %s, want %s\n", what, got, want);
}

static void to_hex(const uint8_t *bytes, size_t n, char *out) {
  static const char digits[] = "0123456789abcdef";
  size_t i;
  for (i = 0; i < n; i++) {
    out[2 * i] = digits[bytes[i] >> 4];
    out[2 * i + 1] = digits[bytes[i] & 15];
  }
  out[2 * n] = '\0';
}

static void check_digest(const char *what, const uint8_t *got, const char *want_hex) {
  char hex[2 * SHA256_DIGEST_SIZE + 1];
  to_hex(got, SHA256_DIGEST_SIZE, hex);
  if (strcmp(hex, want_hex) != 0) fail(what, hex, want_hex);
}

static void check_hex(const char *what, const uint8_t *got, size_t n, const char *want_hex) {
  char hex[2 * 256 + 1];
  to_hex(got, n, hex);
  if (strcmp(hex, want_hex) != 0) fail(what, hex, want_hex);
}

// ---- Golden file -------------------------------------------------------------

// Decodes the JSON string whose opening quote is at `*p`. Returns its bytes the
// way asciiBytes would: each character's code, low 8 bits (so a raw UTF-8
// character becomes its code point, not its UTF-8 bytes). `*p` ends just past
// the closing quote. Returns -1 for a malformed string.
static long json_string(const char **p, uint8_t *out) {
  const char *s = *p;
  long n = 0;
  if (*s != '"') return -1;
  s++;
  while (*s != '"') {
    unsigned c;
    if (*s == '\0') return -1;
    if (*s == '\\') {
      s++;
      switch (*s) {
        case '"': case '\\': case '/': c = (unsigned char)*s; break;
        case 'b': c = 8; break;
        case 'f': c = 12; break;
        case 'n': c = 10; break;
        case 'r': c = 13; break;
        case 't': c = 9; break;
        case 'u': { // \uXXXX: one UTF-16 unit, kept as one character
          unsigned i;
          c = 0;
          for (i = 0; i < 4; i++) {
            int d = s[1 + i];
            if (d >= '0' && d <= '9') d -= '0';
            else if (d >= 'a' && d <= 'f') d -= 'a' - 10;
            else if (d >= 'A' && d <= 'F') d -= 'A' - 10;
            else return -1;
            c = c * 16 + (unsigned)d;
          }
          s += 4;
          break;
        }
        default: return -1;
      }
      s++;
    } else if ((unsigned char)*s < 0x80) {
      c = (unsigned char)*s;
      s++;
    } else { // raw UTF-8: decode to the code point
      const unsigned char *u = (const unsigned char *)s;
      size_t extra;
      if ((u[0] & 0xe0) == 0xc0) { c = u[0] & 0x1f; extra = 1; }
      else if ((u[0] & 0xf0) == 0xe0) { c = u[0] & 0x0f; extra = 2; }
      else if ((u[0] & 0xf8) == 0xf0) { c = u[0] & 0x07; extra = 3; }
      else return -1;
      s++;
      while (extra-- > 0) {
        if ((*s & 0xc0) != 0x80) return -1;
        c = c * 64 + ((unsigned char)*s & 0x3f);
        s++;
      }
    }
    out[n++] = (uint8_t)c;
  }
  *p = s + 1;
  return n;
}

// Finds object member `name` (a quoted key) after `*p` and decodes its value,
// a string, NUL-terminated in `out`. Returns the value's length, or -1 when
// absent or malformed.
static long json_member(const char **p, const char *name, uint8_t *out) {
  char key[32];
  const char *s;
  long n;
  snprintf(key, sizeof key, "\"%s\"", name);
  s = strstr(*p, key);
  if (s == NULL) return -1;
  s += strlen(key);
  while (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r' || *s == ':') s++;
  n = json_string(&s, out);
  if (n < 0) return -1;
  out[n] = 0;
  *p = s;
  return n;
}

static void test_goldens(const char *path, const uint8_t *file) {
  static uint8_t keyhex[1 << 16], message[1 << 16], mac[1 << 16], keybytes[1 << 16];
  const size_t limit = sizeof keyhex;
  const char *p = (const char *)file;
  unsigned vectors = 0, via_bolus_mac = 0, expected = 0;
  long msglen, maclen;
  const char *scan = (const char *)file;

  while ((scan = strstr(scan, "\"keyHex\"")) != NULL) {
    expected++;
    scan += 8;
  }

  while (json_member(&p, "keyHex", keyhex) >= 0) { // -1 only: a key may be ""
    HmacKey hmac;
    uint8_t digest[SHA256_DIGEST_SIZE];
    char hex[2 * SHA256_DIGEST_SIZE + 1];
    char label[96];
    size_t keylen = strlen((const char *)keyhex);
    msglen = json_member(&p, "message", message);
    maclen = json_member(&p, "mac", mac);
    if (msglen < 0 || maclen != BOLUS_MAC_HEX_SIZE - 1) {
      printf("FAIL malformed vector %u\n", vectors);
      failures++;
      return;
    }
    snprintf(label, sizeof label, "vector %u (HMAC-SHA256, %ld-byte message)", vectors, msglen);

    if (keylen % 2 != 0 || hex_to_bytes((const char *)keyhex, keybytes, limit) != keylen / 2) {
      printf("FAIL vector %u: hex_to_bytes length\n", vectors);
      failures++;
    }
    hmac_key(&hmac, keybytes, keylen / 2);
    hmac_sha256(&hmac, message, (size_t)msglen, digest);
    to_hex(digest, sizeof digest, hex);
    hex[BOLUS_MAC_HEX_SIZE - 1] = '\0';
    if (strcmp(hex, (const char *)mac) != 0) fail(label, hex, (const char *)mac);

    // bolus_mac takes a C string, so only messages without a NUL can go in.
    if (memchr(message, 0, (size_t)msglen) == NULL) {
      char out[BOLUS_MAC_HEX_SIZE + 8];
      memset(out, '@', sizeof out);
      message[msglen] = 0;
      bolus_mac(&hmac, (const char *)message, out);
      if (strcmp(out, (const char *)mac) != 0) {
        snprintf(label, sizeof label, "vector %u (bolus_mac)", vectors);
        fail(label, out, (const char *)mac);
      }
      if (out[BOLUS_MAC_HEX_SIZE - 1] != '\0' || out[BOLUS_MAC_HEX_SIZE] != '@') {
        printf("FAIL vector %u: bolus_mac wrote past its NUL\n", vectors);
        failures++;
      }
      via_bolus_mac++;
    }
    vectors++;
  }
  if (vectors != expected) {
    // Every "keyHex" in the file must have been read: stopping early would
    // silently test less than the golden holds.
    printf("FAIL read %u of %u vectors in %s (reader stopped near offset %ld)\n",
           vectors, expected, path, (long)(p - (const char *)file));
    failures++;
    return;
  }
  if (vectors == 0) {
    printf("FAIL no vectors found in %s\n", path);
    failures++;
    return;
  }
  printf("signing vectors: %u OK (%u through bolus_mac, %u with a NUL in the message through "
         "hmac_sha256 only)\n",
         vectors, via_bolus_mac, vectors - via_bolus_mac);
}

// ---- Known answers ------------------------------------------------------------

static void test_sha256_known(void) {
  static char million[1000000];
  uint8_t out[SHA256_DIGEST_SIZE];

  memset(million, 'a', sizeof million);
  sha256(NULL, 0, out);
  check_digest("sha256(\"\")", out, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
  sha256((const uint8_t *)"abc", 3, out);
  check_digest("sha256(\"abc\")", out,
               "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
  // 56 bytes: padding spills into a second block.
  sha256((const uint8_t *)"abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq", 56, out);
  check_digest("sha256(56 bytes)", out,
               "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
  // FIPS 180's million-byte example: many blocks (its bit length still fits in
  // 32 bits, so the upper half of the 64-bit length is not exercised here).
  sha256((const uint8_t *)million, sizeof million, out);
  check_digest("sha256(1,000,000 x 'a')", out,
               "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
}

static void test_hmac_rfc4231(void) {
  uint8_t keybytes[131], out[SHA256_DIGEST_SIZE];
  HmacKey key;

  memset(keybytes, 0xaa, sizeof keybytes);
  // Test case 2: a 4-byte key.
  hmac_key(&key, (const uint8_t *)"Jefe", 4);
  hmac_sha256(&key, (const uint8_t *)"what do ya want for nothing?", 28, out);
  check_digest("RFC 4231 case 2", out,
               "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843");
  // Test case 1: a 20-byte key.
  memset(keybytes, 0x0b, 20);
  hmac_key(&key, keybytes, 20);
  hmac_sha256(&key, (const uint8_t *)"Hi There", 8, out);
  check_digest("RFC 4231 case 1", out,
               "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7");
  // An empty message may come with a NULL pointer.
  hmac_key(&key, (const uint8_t *)"Jefe", 4);
  hmac_sha256(&key, NULL, 0, out);
  check_digest("HMAC with an empty message (NULL, 0)", out,
               "923598ca6d64af2a5dba79dcd021a8a0fe5c5f557519adaaf0ad532d4506dd30");
  // Test cases 6 and 7: the 131-byte key is hashed first.
  memset(keybytes, 0xaa, sizeof keybytes);
  hmac_key(&key, keybytes, sizeof keybytes);
  hmac_sha256(&key,
              (const uint8_t *)"Test Using Larger Than Block-Size Key - Hash Key First", 54,
              out);
  check_digest("RFC 4231 case 6", out,
               "60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54");
  hmac_sha256(&key,
              (const uint8_t *)"This is a test using a larger than block-size key and a larger "
                               "than block-size data. The key needs to be hashed before being "
                               "used by the HMAC algorithm.",
              152, out);
  check_digest("RFC 4231 case 7", out,
               "9b09ffa71b942fcb27635fbcd5b0e944bfdc63644f0713938a7f51535c3a35e2");
}

static void test_hex_to_bytes(void) {
  static const struct {
    const char *hex;
    size_t max;
    const char *want;
    size_t want_len;
  } cases[] = {
      {"", 16, "", 0},
      {"00ff10", 16, "00ff10", 3},
      {"ABCdef", 16, "abcdef", 3},
      {"abc", 16, "ab", 1},          // odd length drops the last character
      {"zz", 16, "00", 1},           // no digits: NaN, which is 0
      {"g0", 16, "00", 1},           // no digits in the pair: 0
      {" 1", 16, "01", 1},           // leading whitespace is skipped
      {"1 ", 16, "01", 1},
      {"+a", 16, "0a", 1},
      {"-1", 16, "ff", 1},           // -1, kept to 8 bits
      {"-f", 16, "f1", 1},
      {"--1", 16, "00", 1},
      {"0x", 16, "00", 1},
      {"x1", 16, "00", 1},
      {"0x1f", 16, "001f", 2},
      {"-1-1", 16, "ffff", 2},
      {" 1  f", 16, "0100", 2},
      {"00112233", 2, "0011", 2},    // `max` limits the output
      {"0011", 0, "", 0},
  };
  size_t i;
  for (i = 0; i < sizeof cases / sizeof cases[0]; i++) {
    uint8_t out[32];
    char label[64];
    size_t n = hex_to_bytes(cases[i].hex, out, cases[i].max);
    snprintf(label, sizeof label, "hex_to_bytes(\"%s\", max %lu)", cases[i].hex,
             (unsigned long)cases[i].max);
    if (n != cases[i].want_len) {
      char got[32];
      snprintf(got, sizeof got, "%lu", (unsigned long)n);
      char want[32];
      snprintf(want, sizeof want, "%lu", (unsigned long)cases[i].want_len);
      fail(label, got, want);
    }
    check_hex(label, out, n, cases[i].want);
  }
}

static void test_bolus_mac_ascii(void) {
  // bolus_mac converts the message itself, so it must agree with hmac_sha256
  // over the same bytes, for key and message lengths around one block.
  // Messages that need no, one or several conversion blocks: 0, 54 and 150
  // characters.
#define TEXT150                                                                  \
  "0123456789012345678901234567890123456789012345678901234567890123456789"       \
  "0123456789012345678901234567890123456789012345678901234567890123456789"       \
  "0123456789"
  static const char *messages[] = {"", "v1|0123456789abcdef|1|1798000000|signedbolus|1.5|30",
                                   TEXT150};
  uint8_t keybytes[100];
  HmacKey key;
  char mac[BOLUS_MAC_HEX_SIZE];
  size_t i;
  uint8_t digest[SHA256_DIGEST_SIZE];
  char hex[2 * SHA256_DIGEST_SIZE + 1];

  if (strlen(messages[2]) != 150) {
    printf("FAIL test message length %lu\n", (unsigned long)strlen(messages[2]));
    failures++;
  }
  for (i = 0; i < sizeof keybytes; i++) keybytes[i] = (uint8_t)(i * 7 + 3);
  // Key lengths 0 to 100 bytes, step 12, so past one block.
  for (i = 0; i <= sizeof keybytes; i += 12) {
    size_t m;
    hmac_key(&key, keybytes, i);
    for (m = 0; m < sizeof messages / sizeof messages[0]; m++) {
      // Must equal the first 16 bytes of the full HMAC, which the goldens
      // and RFC 4231 verify against Node.
      bolus_mac(&key, messages[m], mac);
      hmac_sha256(&key, (const uint8_t *)messages[m], strlen(messages[m]), digest);
      to_hex(digest, sizeof digest, hex);
      hex[BOLUS_MAC_HEX_SIZE - 1] = '\0';
      if (strcmp(mac, hex) != 0) fail("bolus_mac is the truncated HMAC", mac, hex);
    }
  }
}

int main(int argc, char **argv) {
  const char *path = argc > 1 ? argv[1] : "scripts/goldens/signing-vectors.json";
  FILE *f = fopen(path, "rb");
  uint8_t *file = NULL;
  size_t size = 0;
  if (f == NULL) {
    printf("cannot open %s (run from the repository root, or pass its path)\n", path);
    return 2;
  }
  if (fseek(f, 0, SEEK_END) == 0) size = (size_t)ftell(f);
  rewind(f);
  file = malloc(size + 1);
  if (file == NULL) {
    printf("out of memory\n");
    return 2;
  }
  if (fread(file, 1, size, f) != size) {
    printf("cannot read %s\n", path);
    return 2;
  }
  file[size] = 0;
  fclose(f);

  test_sha256_known();
  test_hmac_rfc4231();
  test_hex_to_bytes();
  test_bolus_mac_ascii();
  test_goldens(path, file);
  free(file);

  if (failures == 0) {
    printf("PASS sha256: FIPS 180 digests, RFC 4231 HMACs, hex_to_bytes, bolus_mac\n");
    return 0;
  }
  printf("%d failure(s)\n", failures);
  return 1;
}
