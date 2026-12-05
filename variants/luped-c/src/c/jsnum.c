#include "jsnum.h"

#include <math.h>
#include <stdint.h>
#include <string.h>

// Powers of ten that doubles hold exactly.
static const double POW10[] = {1e0,  1e1,  1e2,  1e3,  1e4,  1e5,  1e6,  1e7,  1e8,  1e9,  1e10, 1e11,
                               1e12, 1e13, 1e14, 1e15, 1e16, 1e17, 1e18, 1e19, 1e20, 1e21, 1e22};

// x * 10^e: rounded once when 10^e is exact; otherwise in exact 1e22 steps,
// so no intermediate result overflows or underflows (not correctly rounded
// then, which only matters far outside a CGM's values).
static double scale10(double x, int e) {
  while (e > 22) {
    x *= 1e22;
    e -= 22;
  }
  while (e < -22) {
    x /= 1e22;
    e += 22;
  }
  return e >= 0 ? x * POW10[e] : x / POW10[-e];
}

static double pow10i(int e) {
  if (e >= 0 && e <= 22) return POW10[e];
  if (e < 0 && e >= -22) return 1 / POW10[-e];
  return scale10(1, e);
}

// fdlibm's e_sqrt.c bit-by-bit square root (as newlib's), integer only, in
// round-to-nearest. It has no static data, so the app needs no relocations
// in its code.
double js_sqrt(double x) {
  uint64_t bits;
  memcpy(&bits, &x, sizeof(bits));
  int32_t ix0 = (int32_t)(bits >> 32);
  uint32_t ix1 = (uint32_t)bits;
  const uint32_t sign = 0x80000000u;
  if ((ix0 & 0x7ff00000) == 0x7ff00000) return x * x + x;  // inf, NaN
  if (ix0 <= 0) {
    if (((ix0 & (int32_t)~sign) | (int32_t)ix1) == 0) return x;  // +-0
    if (ix0 < 0) return (x - x) / (x - x);                        // negative: NaN
  }
  int32_t m = ix0 >> 20;
  if (m == 0) {  // subnormal
    while (ix0 == 0) {
      m -= 21;
      ix0 |= (int32_t)(ix1 >> 11);
      ix1 <<= 21;
    }
    int32_t i;
    for (i = 0; (ix0 & 0x00100000) == 0; i++) ix0 <<= 1;
    m -= i - 1;
    if (i) ix0 |= (int32_t)(ix1 >> (32 - i));
    ix1 <<= i;
  }
  m -= 1023;
  ix0 = (ix0 & 0x000fffff) | 0x00100000;
  if (m & 1) {
    ix0 += ix0 + (int32_t)((ix1 & sign) >> 31);
    ix1 += ix1;
  }
  m >>= 1;
  ix0 += ix0 + (int32_t)((ix1 & sign) >> 31);
  ix1 += ix1;
  int32_t q = 0, s0 = 0, t;
  uint32_t q1 = 0, s1 = 0, t1, r = 0x00200000;
  while (r != 0) {
    t = s0 + (int32_t)r;
    if (t <= ix0) {
      s0 = t + (int32_t)r;
      ix0 -= t;
      q += (int32_t)r;
    }
    ix0 += ix0 + (int32_t)((ix1 & sign) >> 31);
    ix1 += ix1;
    r >>= 1;
  }
  r = sign;
  while (r != 0) {
    t1 = s1 + r;
    t = s0;
    if ((t < ix0) || ((t == ix0) && (t1 <= ix1))) {
      s1 = t1 + r;
      if (((t1 & sign) == sign) && (s1 & sign) == 0) s0 += 1;
      ix0 -= t;
      if (ix1 < t1) ix0 -= 1;
      ix1 -= t1;
      q1 += r;
    }
    ix0 += ix0 + (int32_t)((ix1 & sign) >> 31);
    ix1 += ix1;
    r >>= 1;
  }
  // Round to nearest (fdlibm finds the direction with one +- tiny).
  if ((ix0 | (int32_t)ix1) != 0) {
    if (q1 == 0xffffffffu) {
      q1 = 0;
      q += 1;
    } else {
      q1 += (q1 & 1);
    }
  }
  int32_t hi = (q >> 1) + 0x3fe00000;
  uint32_t lo = q1 >> 1;
  if ((q & 1) == 1) lo |= sign;
  hi += (m << 20);
  bits = ((uint64_t)(uint32_t)hi << 32) | lo;
  double z;
  memcpy(&z, &bits, sizeof(z));
  return z;
}

static int put(char *out, size_t cap, const char *s, size_t n) {
  if (cap) {
    size_t m = n < cap - 1 ? n : cap - 1;
    memcpy(out, s, m);
    out[m] = 0;
  }
  return (int)n;
}

double js_round(double x) {
  if (isnan(x) || isinf(x)) return x;
  double r = floor(x + 0.5);
  // x + 0.5 rounds up for the largest double below 0.5.
  if (r - x > 0.5) r -= 1;
  if (r == 0 && (x < 0 || signbit(x))) return -0.0;
  return r;
}

static int u64_digits(uint64_t v, char *buf) {
  char tmp[24];
  int n = 0;
  do {
    tmp[n++] = (char)('0' + v % 10);
    v /= 10;
  } while (v);
  for (int i = 0; i < n; i++) buf[i] = tmp[n - 1 - i];
  return n;
}

int js_to_fixed(double x, int digits, char *out, size_t cap) {
  if (isnan(x)) return put(out, cap, "NaN", 3);
  if (fabs(x) >= 1e21 || isinf(x)) return js_number_to_string(x, out, cap);
  if (digits < 0) digits = 0;
  if (digits > 3) digits = 3;
  char buf[48];
  size_t n = 0;
  if (x < 0) {
    buf[n++] = '-';
    x = -x;
  }
  uint64_t q;
  if (x >= 9007199254740992.0) {
    // An integer already (below 1e21 < 2^70): its exact digits, from
    // mantissa << e in four 32-bit limbs divided down by 10.
    uint64_t raw;
    memcpy(&raw, &x, sizeof(raw));
    int shift = (int)((raw >> 52) & 0x7ff) - 1075;
    uint64_t m = (raw & ((1ULL << 52) - 1)) | (1ULL << 52);
    uint32_t limb[4] = {(uint32_t)m, (uint32_t)(m >> 32), 0, 0};
    for (int i = 0; i < shift; i++) {
      uint32_t carry = 0;
      for (int j = 0; j < 4; j++) {
        uint32_t next = limb[j] >> 31;
        limb[j] = (limb[j] << 1) | carry;
        carry = next;
      }
    }
    char rev[32];
    int k = 0;
    while ((limb[0] | limb[1] | limb[2] | limb[3]) && k < 30) {
      uint64_t rem = 0;
      for (int j = 3; j >= 0; j--) {
        uint64_t cur = (rem << 32) | limb[j];
        limb[j] = (uint32_t)(cur / 10);
        rem = cur % 10;
      }
      rev[k++] = (char)('0' + rem);
    }
    while (k) buf[n++] = rev[--k];
    if (digits) {
      buf[n++] = '.';
      for (int i = 0; i < digits; i++) buf[n++] = '0';
    }
    return put(out, cap, buf, n);
  }
  // x = m * 2^e exactly.
  uint64_t bits;
  memcpy(&bits, &x, sizeof(bits));
  int exponent = (int)((bits >> 52) & 0x7ff);
  uint64_t mantissa = bits & ((1ULL << 52) - 1);
  if (exponent)
    mantissa |= 1ULL << 52;
  else
    exponent = 1;
  int e = exponent - 1075;
  uint64_t scale = 1;
  for (int i = 0; i < digits; i++) scale *= 10;
  uint64_t product = mantissa * scale;  // < 2^63
  if (e >= 0) {
    q = product << e;  // x < 2^53, so e is 0 here
  } else {
    int shift = -e;
    if (shift >= 64) {
      q = 0;
    } else {
      q = product >> shift;
      uint64_t rest = product & ((1ULL << shift) - 1);
      uint64_t half = 1ULL << (shift - 1);
      // Ties go to the larger n.
      if (rest >= half) q += 1;
    }
  }
  char d[24];
  int len = u64_digits(q, d);
  if (digits == 0) {
    memcpy(buf + n, d, (size_t)len);
    n += (size_t)len;
    return put(out, cap, buf, n);
  }
  // Pad so there is at least one digit before the point.
  int pad = digits + 1 - len;
  char full[32];
  int f = 0;
  for (int i = 0; i < pad; i++) full[f++] = '0';
  memcpy(full + f, d, (size_t)len);
  f += len;
  memcpy(buf + n, full, (size_t)(f - digits));
  n += (size_t)(f - digits);
  buf[n++] = '.';
  memcpy(buf + n, full + f - digits, (size_t)digits);
  n += (size_t)digits;
  return put(out, cap, buf, n);
}

int js_number_to_string(double x, char *out, size_t cap) {
  if (isnan(x)) return put(out, cap, "NaN", 3);
  if (isinf(x)) return x < 0 ? put(out, cap, "-Infinity", 9) : put(out, cap, "Infinity", 8);
  if (x == 0) return put(out, cap, "0", 1);
  char buf[48];
  size_t n = 0;
  if (x < 0) {
    buf[n++] = '-';
    x = -x;
  }
  // Integers below 2^53 print exactly.
  if (x < 9007199254740992.0 && x == floor(x)) {
    n += (size_t)u64_digits((uint64_t)x, buf + n);
    return put(out, cap, buf, n);
  }
  // Shortest digits s (k of them) with s * 10^(e - k + 1) == x.
  // The decimal exponent without libm's log10.
  int e = 0;
  while (e < 400 && pow10i(e + 1) <= x) e++;
  while (e > -400 && pow10i(e) > x) e--;
  uint64_t s = 0;
  int k = 0;
  for (int p = 1; p <= 17; p++) {
    double scaled = scale10(x, p - 1 - e);
    double r = floor(scaled + 0.5);
    if (!(r >= 0 && r < 1e19)) continue;  // only for the far ends of the double range
    uint64_t candidate = (uint64_t)r;
    int ce = e;
    int cp = p;
    if (candidate >= (uint64_t)pow10i(p)) {
      candidate /= 10;
      ce += 1;
    }
    double back = scale10((double)candidate, ce - cp + 1);
    if (back == x || p == 17) {
      s = candidate;
      k = cp;
      e = ce;
      break;
    }
  }
  // Drop trailing zeros.
  while (k > 1 && s % 10 == 0) {
    s /= 10;
    k -= 1;
  }
  char d[24];
  int len = u64_digits(s, d);
  k = len;
  int point = e + 1;  // the ECMAScript n
  if (k <= point && point <= 21) {
    memcpy(buf + n, d, (size_t)k);
    n += (size_t)k;
    for (int i = 0; i < point - k; i++) buf[n++] = '0';
  } else if (0 < point && point <= 21) {
    memcpy(buf + n, d, (size_t)point);
    n += (size_t)point;
    buf[n++] = '.';
    memcpy(buf + n, d + point, (size_t)(k - point));
    n += (size_t)(k - point);
  } else if (-6 < point && point <= 0) {
    buf[n++] = '0';
    buf[n++] = '.';
    for (int i = 0; i < -point; i++) buf[n++] = '0';
    memcpy(buf + n, d, (size_t)k);
    n += (size_t)k;
  } else {
    buf[n++] = d[0];
    if (k > 1) {
      buf[n++] = '.';
      memcpy(buf + n, d + 1, (size_t)(k - 1));
      n += (size_t)(k - 1);
    }
    buf[n++] = 'e';
    int exp = point - 1;
    buf[n++] = exp < 0 ? '-' : '+';
    n += (size_t)u64_digits((uint64_t)(exp < 0 ? -exp : exp), buf + n);
  }
  return put(out, cap, buf, n);
}

static bool js_space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\v' || c == '\f' || c == '\r'; }

double js_parse_number(const char *s, size_t len, bool *ok) {
  size_t a = 0, b = len;
  while (a < b && js_space(s[a])) a++;
  while (b > a && js_space(s[b - 1])) b--;
  *ok = true;
  if (a == b) return 0;
  const char *p = s + a;
  size_t n = b - a;
  // 0x, 0o, 0b: unsigned only.
  if (n > 2 && p[0] == '0' && (p[1] == 'x' || p[1] == 'X' || p[1] == 'o' || p[1] == 'O' || p[1] == 'b' || p[1] == 'B')) {
    int base = (p[1] == 'x' || p[1] == 'X') ? 16 : (p[1] == 'o' || p[1] == 'O') ? 8 : 2;
    double v = 0;
    for (size_t i = 2; i < n; i++) {
      char c = p[i];
      int digit = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : 99;
      if (digit >= base) {
        *ok = false;
        return NAN;
      }
      v = v * base + digit;
    }
    return v;
  }
  bool negative = false;
  size_t i = 0;
  if (p[0] == '+' || p[0] == '-') {
    negative = p[0] == '-';
    i = 1;
  }
  if (n - i == 8 && memcmp(p + i, "Infinity", 8) == 0) return negative ? -INFINITY : INFINITY;
  uint64_t mantissa = 0;
  int digits = 0, exp10 = 0;
  bool any = false;
  while (i < n && p[i] >= '0' && p[i] <= '9') {
    any = true;
    if (digits < 19) {
      if (mantissa || p[i] != '0') {
        mantissa = mantissa * 10 + (uint64_t)(p[i] - '0');
        digits++;
      }
    } else {
      exp10++;
    }
    i++;
  }
  if (i < n && p[i] == '.') {
    i++;
    while (i < n && p[i] >= '0' && p[i] <= '9') {
      any = true;
      if (digits < 19) {
        if (mantissa || p[i] != '0') {
          mantissa = mantissa * 10 + (uint64_t)(p[i] - '0');
          digits++;
        }
        exp10--;
      }
      i++;
    }
  }
  if (!any) {
    *ok = false;
    return NAN;
  }
  if (i < n && (p[i] == 'e' || p[i] == 'E')) {
    i++;
    bool eneg = false;
    if (i < n && (p[i] == '+' || p[i] == '-')) {
      eneg = p[i] == '-';
      i++;
    }
    if (i >= n || p[i] < '0' || p[i] > '9') {
      *ok = false;
      return NAN;
    }
    int e = 0;
    while (i < n && p[i] >= '0' && p[i] <= '9') {
      if (e < 10000) e = e * 10 + (p[i] - '0');
      i++;
    }
    exp10 += eneg ? -e : e;
  }
  if (i != n) {
    *ok = false;
    return NAN;
  }
  double v;
  if (mantissa == 0)
    v = 0;
  else if (mantissa < (1ULL << 53) && exp10 >= -22 && exp10 <= 22)
    v = scale10((double)mantissa, exp10);  // one correctly rounded operation
  else if (mantissa < (1ULL << 53) && exp10 > 22 && exp10 <= 22 + 15)
    v = (double)mantissa * POW10[exp10 - 22] * 1e22;
  else
    v = scale10((double)mantissa, exp10);
  return negative ? -v : v;
}
