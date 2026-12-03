#include "val.h"

#include <math.h>
#include <string.h>

#include "jsnum.h"

// Cut to VAL_TEXT - 1 bytes, never inside a UTF-8 character.
static void copy_text(char *out, const char *s, size_t len) {
  if (len > VAL_TEXT - 1) {
    len = VAL_TEXT - 1;
    while (len > 0 && ((unsigned char)s[len] & 0xc0) == 0x80) len--;
  }
  memcpy(out, s, len);
  out[len] = 0;
}

void val_undefined(Val *v) {
  memset(v, 0, sizeof(*v));
  v->type = JV_UNDEFINED;
}

void val_null(Val *v) {
  memset(v, 0, sizeof(*v));
  v->type = JV_NULL;
}

void val_number(Val *v, double n) {
  memset(v, 0, sizeof(*v));
  v->type = JV_NUMBER;
  v->num = n;
}

void val_string(Val *v, const char *s) {
  memset(v, 0, sizeof(*v));
  v->type = JV_STRING;
  copy_text(v->text, s, strlen(s));
}

void val_from_json(Val *v, const JvPool *pool, const JVal *j) {
  memset(v, 0, sizeof(*v));
  v->type = j->type;
  switch (j->type) {
    case JV_BOOL:
    case JV_NUMBER:
      v->num = j->num;
      break;
    case JV_STRING:
      copy_text(v->text, j->str, j->len);
      break;
    case JV_ARRAY:
    case JV_OBJECT: {
      char buffer[VAL_TEXT * 2];
      int n = jv_stringify(pool, j, buffer, sizeof(buffer));
      if (n > 0) copy_text(v->text, buffer, (size_t)n);
      break;
    }
    default:
      break;
  }
}

bool val_nullish(const Val *v) { return v->type == JV_UNDEFINED || v->type == JV_NULL; }

bool val_truthy(const Val *v) {
  switch (v->type) {
    case JV_BOOL:
    case JV_NUMBER:
      return v->num != 0 && !isnan(v->num);
    case JV_STRING:
      return v->text[0] != 0;
    case JV_ARRAY:
    case JV_OBJECT:
      return true;
    default:
      return false;
  }
}

double val_to_number(const Val *v) {
  switch (v->type) {
    case JV_NULL:
      return 0;
    case JV_BOOL:
    case JV_NUMBER:
      return v->num;
    case JV_STRING: {
      bool ok;
      return js_parse_number(v->text, strlen(v->text), &ok);
    }
    case JV_ARRAY:
      // Number([]) and Number([null]) are 0, Number([n]) is n; longer arrays are NaN.
      if (strcmp(v->text, "[]") == 0 || strcmp(v->text, "[null]") == 0) return 0;
      {
        size_t len = strlen(v->text);
        if (len > 2 && strchr(v->text + 1, ',') == NULL && v->text[1] != '[') {
          bool ok;
          const char *s = v->text + 1;
          if (*s == '"') return js_parse_number(s + 1, len - 4, &ok);
          return js_parse_number(s, len - 2, &ok);
        }
      }
      return NAN;
    default:
      return NAN;
  }
}

static int put(char *out, size_t cap, const char *s) {
  size_t len = strlen(s);
  if (cap) {
    size_t n = len < cap - 1 ? len : cap - 1;
    memcpy(out, s, n);
    out[n] = 0;
  }
  return (int)len;
}

int val_to_string(const Val *v, char *out, size_t cap) {
  switch (v->type) {
    case JV_UNDEFINED:
      return put(out, cap, "undefined");
    case JV_NULL:
      return put(out, cap, "null");
    case JV_BOOL:
      return put(out, cap, v->num ? "true" : "false");
    case JV_NUMBER:
      return js_number_to_string(v->num, out, cap);
    case JV_STRING:
      return put(out, cap, v->text);
    case JV_OBJECT:
      return put(out, cap, "[object Object]");
    case JV_ARRAY: {
      // String([1, "a", null]) is "1,a,": the JSON text without brackets and
      // quotes, null as empty (good enough for the flat arrays a host could
      // send by mistake).
      size_t n = 0;
      for (const char *s = v->text; *s; s++) {
        if (*s == '[' || *s == ']' || *s == '"') continue;
        if (strncmp(s, "null", 4) == 0 && (s[-1] == '[' || s[-1] == ',') && (s[4] == ',' || s[4] == ']')) {
          s += 3;
          continue;
        }
        if (n + 1 < cap) out[n] = *s;
        n++;
      }
      if (cap) out[n < cap ? n : cap - 1] = 0;
      return (int)n;
    }
  }
  return put(out, cap, "");
}

bool val_strict_equal(const Val *a, const Val *b) {
  if (a->type != b->type) return false;
  switch (a->type) {
    case JV_UNDEFINED:
    case JV_NULL:
      return true;
    case JV_BOOL:
    case JV_NUMBER:
      return a->num == b->num;
    case JV_STRING:
      return strcmp(a->text, b->text) == 0;
    default:
      return false;  // different objects
  }
}

int val_json(const Val *v, char *out, size_t cap) {
  switch (v->type) {
    case JV_UNDEFINED:
      if (cap) out[0] = 0;
      return -1;
    case JV_NULL:
      return put(out, cap, "null");
    case JV_BOOL:
      return put(out, cap, v->num ? "true" : "false");
    case JV_NUMBER:
      if (isnan(v->num) || isinf(v->num)) return put(out, cap, "null");
      return js_number_to_string(v->num, out, cap);
    case JV_STRING: {
      static const char hex[] = "0123456789abcdef";
      size_t n = 0;
#define EMIT(c)                     \
  do {                              \
    if (n + 1 < cap) out[n] = (c);  \
    n++;                            \
  } while (0)
      EMIT('"');
      for (const unsigned char *s = (const unsigned char *)v->text; *s; s++) {
        unsigned char c = *s;
        if (c == '"' || c == '\\') {
          EMIT('\\');
          EMIT((char)c);
        } else if (c == '\n') {
          EMIT('\\');
          EMIT('n');
        } else if (c == '\t') {
          EMIT('\\');
          EMIT('t');
        } else if (c == '\r') {
          EMIT('\\');
          EMIT('r');
        } else if (c == '\b') {
          EMIT('\\');
          EMIT('b');
        } else if (c == '\f') {
          EMIT('\\');
          EMIT('f');
        } else if (c < 0x20) {
          EMIT('\\');
          EMIT('u');
          EMIT('0');
          EMIT('0');
          EMIT(hex[c >> 4]);
          EMIT(hex[c & 15]);
        } else {
          EMIT((char)c);
        }
      }
      EMIT('"');
#undef EMIT
      if (cap) out[n < cap ? n : cap - 1] = 0;
      return (int)n;
    }
    default:
      return put(out, cap, v->text);
  }
}
