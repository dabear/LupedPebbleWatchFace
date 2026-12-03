#pragma once
// Building short strings without printf (the watch's has no floats).
#include <stddef.h>
#include <stdint.h>

typedef struct {
  char *buf;
  size_t cap, len;
} StrBuf;

void sb_init(StrBuf *sb, char *buf, size_t cap);
void sb_str(StrBuf *sb, const char *s);
void sb_strn(StrBuf *sb, const char *s, size_t n);
void sb_char(StrBuf *sb, char c);
void sb_int(StrBuf *sb, int64_t v);
void sb_num(StrBuf *sb, double v);         // String(number)
void sb_fixed(StrBuf *sb, double v, int digits);  // number.toFixed(digits)
void sb_pad2(StrBuf *sb, int v);           // String(v).padStart(2, "0")
