#include "strbuf.h"

#include <string.h>

#include "jsnum.h"

void sb_init(StrBuf *sb, char *buf, size_t cap) {
  sb->buf = buf;
  sb->cap = cap;
  sb->len = 0;
  if (cap) buf[0] = 0;
}

void sb_strn(StrBuf *sb, const char *s, size_t n) {
  for (size_t i = 0; i < n; i++) {
    if (sb->len + 1 < sb->cap) sb->buf[sb->len++] = s[i];
  }
  if (sb->cap) sb->buf[sb->len] = 0;
}

void sb_str(StrBuf *sb, const char *s) { sb_strn(sb, s, strlen(s)); }

void sb_char(StrBuf *sb, char c) { sb_strn(sb, &c, 1); }

void sb_int(StrBuf *sb, int64_t v) {
  char digits[24];
  int n = 0;
  uint64_t u = v < 0 ? (uint64_t)(-(v + 1)) + 1 : (uint64_t)v;
  do {
    digits[n++] = (char)('0' + u % 10);
    u /= 10;
  } while (u);
  if (v < 0) sb_char(sb, '-');
  while (n) sb_char(sb, digits[--n]);
}

void sb_num(StrBuf *sb, double v) {
  char text[40];
  js_number_to_string(v, text, sizeof(text));
  sb_str(sb, text);
}

void sb_fixed(StrBuf *sb, double v, int digits) {
  char text[48];
  js_to_fixed(v, digits, text, sizeof(text));
  sb_str(sb, text);
}

void sb_pad2(StrBuf *sb, int v) {
  if (v >= 0 && v < 10) sb_char(sb, '0');
  sb_int(sb, v);
}
