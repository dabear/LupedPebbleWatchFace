#include "jval.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "jsnum.h"

#define JV_MAX_DEPTH 32
// Elements of every array still open: DATA's 17 plus a 64-reading history fit.
#define JV_SCRATCH 96

// Elements of the arrays being parsed, before they move to the pool. On the
// heap, once: the watch app image's static size is capped at 64 KB.
static JVal *scratch;

typedef struct {
  JvPool *pool;
  const char *p, *end;
  int depth;
  int top;  // scratch stack height
} Parser;

static void skip_ws(Parser *ps) {
  while (ps->p < ps->end && (*ps->p == ' ' || *ps->p == '\t' || *ps->p == '\n' || *ps->p == '\r')) ps->p++;
}

static bool lit(Parser *ps, const char *word) {
  size_t n = strlen(word);
  if ((size_t)(ps->end - ps->p) < n || memcmp(ps->p, word, n) != 0) return false;
  ps->p += n;
  return true;
}

static bool emit_byte(Parser *ps, char c) {
  JvPool *pool = ps->pool;
  if (pool->strused + 1 >= pool->strcap) return false;
  pool->strbuf[pool->strused++] = c;
  return true;
}

static bool emit_utf8(Parser *ps, uint32_t cp) {
  if (cp < 0x80) return emit_byte(ps, (char)cp);
  if (cp < 0x800) return emit_byte(ps, (char)(0xc0 | (cp >> 6))) && emit_byte(ps, (char)(0x80 | (cp & 0x3f)));
  if (cp < 0x10000)
    return emit_byte(ps, (char)(0xe0 | (cp >> 12))) && emit_byte(ps, (char)(0x80 | ((cp >> 6) & 0x3f))) &&
           emit_byte(ps, (char)(0x80 | (cp & 0x3f)));
  return emit_byte(ps, (char)(0xf0 | (cp >> 18))) && emit_byte(ps, (char)(0x80 | ((cp >> 12) & 0x3f))) &&
         emit_byte(ps, (char)(0x80 | ((cp >> 6) & 0x3f))) && emit_byte(ps, (char)(0x80 | (cp & 0x3f)));
}

static int hex4(Parser *ps, uint32_t *out) {
  if (ps->end - ps->p < 4) return 0;
  uint32_t v = 0;
  for (int i = 0; i < 4; i++) {
    char c = ps->p[i];
    int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
    if (d < 0) return 0;
    v = v * 16 + (uint32_t)d;
  }
  ps->p += 4;
  *out = v;
  return 1;
}

static bool parse_string(Parser *ps, JVal *v) {
  // At the opening quote.
  ps->p++;
  uint16_t start = ps->pool->strused;
  while (true) {
    if (ps->p >= ps->end) return false;
    unsigned char c = (unsigned char)*ps->p++;
    if (c == '"') break;
    if (c < 0x20) return false;
    if (c != '\\') {
      if (!emit_byte(ps, (char)c)) return false;
      continue;
    }
    if (ps->p >= ps->end) return false;
    char e = *ps->p++;
    char simple = e == '"' ? '"' : e == '\\' ? '\\' : e == '/' ? '/' : e == 'b' ? '\b' : e == 'f' ? '\f'
                : e == 'n' ? '\n' : e == 'r' ? '\r' : e == 't' ? '\t' : 0;
    if (simple) {
      if (!emit_byte(ps, simple)) return false;
      continue;
    }
    if (e != 'u') return false;
    uint32_t cp;
    if (!hex4(ps, &cp)) return false;
    if (cp >= 0xd800 && cp <= 0xdbff && ps->end - ps->p >= 6 && ps->p[0] == '\\' && ps->p[1] == 'u') {
      const char *save = ps->p;
      ps->p += 2;
      uint32_t low;
      if (hex4(ps, &low) && low >= 0xdc00 && low <= 0xdfff)
        cp = 0x10000 + ((cp - 0xd800) << 10) + (low - 0xdc00);
      else
        ps->p = save;
    }
    if (cp >= 0xd800 && cp <= 0xdfff) cp = 0xfffd;
    if (!emit_utf8(ps, cp)) return false;
  }
  if (!emit_byte(ps, 0)) return false;
  v->type = JV_STRING;
  v->str = ps->pool->strbuf + start;
  v->len = (uint16_t)(ps->pool->strused - start - 1);
  return true;
}

static bool parse_number(Parser *ps, JVal *v) {
  const char *start = ps->p;
  const char *p = ps->p;
  if (p < ps->end && *p == '-') p++;
  if (p >= ps->end) return false;
  if (*p == '0')
    p++;
  else if (*p >= '1' && *p <= '9')
    while (p < ps->end && *p >= '0' && *p <= '9') p++;
  else
    return false;
  if (p < ps->end && *p == '.') {
    p++;
    if (p >= ps->end || *p < '0' || *p > '9') return false;
    while (p < ps->end && *p >= '0' && *p <= '9') p++;
  }
  if (p < ps->end && (*p == 'e' || *p == 'E')) {
    p++;
    if (p < ps->end && (*p == '+' || *p == '-')) p++;
    if (p >= ps->end || *p < '0' || *p > '9') return false;
    while (p < ps->end && *p >= '0' && *p <= '9') p++;
  }
  bool ok;
  v->type = JV_NUMBER;
  v->num = js_parse_number(start, (size_t)(p - start), &ok);
  ps->p = p;
  return ok;
}

static bool parse_value(Parser *ps, JVal *v);

static bool push(Parser *ps, const JVal *v) {
  if (!scratch || ps->top >= JV_SCRATCH) return false;
  scratch[ps->top++] = *v;
  return true;
}

// Moves the scratch elements from `base` into the pool.
static bool settle(Parser *ps, int base, JVal *v, JvType type) {
  JvPool *pool = ps->pool;
  int count = ps->top - base;
  if (pool->used + count > pool->cap) return false;
  memset(v, 0, sizeof(*v));
  v->type = (uint8_t)type;
  v->first = pool->used;
  v->count = (uint16_t)count;
  memcpy(&pool->nodes[pool->used], &scratch[base], sizeof(JVal) * (size_t)count);
  pool->used = (uint16_t)(pool->used + count);
  ps->top = base;
  return true;
}

static bool parse_container(Parser *ps, JVal *v, bool object) {
  if (++ps->depth > JV_MAX_DEPTH) return false;
  ps->p++;
  int base = ps->top;
  skip_ws(ps);
  char close = object ? '}' : ']';
  if (ps->p < ps->end && *ps->p == close) {
    ps->p++;
  } else {
    while (true) {
      JVal item;
      skip_ws(ps);
      if (object) {
        if (ps->p >= ps->end || *ps->p != '"') return false;
        if (!parse_string(ps, &item) || !push(ps, &item)) return false;
        skip_ws(ps);
        if (ps->p >= ps->end || *ps->p != ':') return false;
        ps->p++;
        skip_ws(ps);
      }
      if (!parse_value(ps, &item) || !push(ps, &item)) return false;
      skip_ws(ps);
      if (ps->p >= ps->end) return false;
      if (*ps->p == ',') {
        ps->p++;
        continue;
      }
      if (*ps->p == close) {
        ps->p++;
        break;
      }
      return false;
    }
  }
  ps->depth--;
  return settle(ps, base, v, object ? JV_OBJECT : JV_ARRAY);
}

static bool parse_value(Parser *ps, JVal *v) {
  skip_ws(ps);
  if (ps->p >= ps->end) return false;
  memset(v, 0, sizeof(*v));
  char c = *ps->p;
  if (c == '"') return parse_string(ps, v);
  if (c == '[') return parse_container(ps, v, false);
  if (c == '{') return parse_container(ps, v, true);
  if (c == '-' || (c >= '0' && c <= '9')) return parse_number(ps, v);
  if (lit(ps, "null")) {
    v->type = JV_NULL;
    return true;
  }
  if (lit(ps, "true")) {
    v->type = JV_BOOL;
    v->num = 1;
    return true;
  }
  if (lit(ps, "false")) {
    v->type = JV_BOOL;
    v->num = 0;
    return true;
  }
  return false;
}

bool jv_parse(JvPool *pool, const char *text, size_t len, JVal *root) {
  if (!scratch) scratch = malloc(sizeof(JVal) * JV_SCRATCH);
  pool->used = 0;
  pool->strused = 0;
  Parser ps = {pool, text, text + len, 0, 0};
  if (!parse_value(&ps, root)) return false;
  skip_ws(&ps);
  return ps.p == ps.end;
}

JVal jv_index(const JvPool *pool, const JVal *array, int i) {
  JVal v;
  memset(&v, 0, sizeof(v));
  v.type = JV_UNDEFINED;
  if (array->type != JV_ARRAY || i < 0 || i >= array->count) return v;
  return pool->nodes[array->first + i];
}

bool jv_truthy(const JVal *v) {
  switch (v->type) {
    case JV_BOOL:
    case JV_NUMBER:
      return v->num != 0 && !isnan(v->num);
    case JV_STRING:
      return v->len > 0;
    case JV_ARRAY:
    case JV_OBJECT:
      return true;
    default:
      return false;
  }
}

bool jv_strict_equal(const JVal *a, const JVal *b) {
  if (a->type != b->type) return false;
  switch (a->type) {
    case JV_UNDEFINED:
    case JV_NULL:
      return true;
    case JV_BOOL:
    case JV_NUMBER:
      return a->num == b->num;
    case JV_STRING:
      return a->len == b->len && memcmp(a->str, b->str, a->len) == 0;
    default:
      return a == b;
  }
}

typedef struct {
  char *out;
  size_t cap, n;
} Out;

static void out_char(Out *o, char c) {
  if (o->n + 1 < o->cap) o->out[o->n] = c;
  o->n++;
}

static void out_str(Out *o, const char *s) {
  while (*s) out_char(o, *s++);
}

static void stringify(const JvPool *pool, const JVal *v, Out *o) {
  switch (v->type) {
    case JV_UNDEFINED:
    case JV_NULL:
      out_str(o, "null");
      break;
    case JV_BOOL:
      out_str(o, v->num ? "true" : "false");
      break;
    case JV_NUMBER: {
      char text[40];
      if (isnan(v->num) || isinf(v->num))
        strcpy(text, "null");
      else
        js_number_to_string(v->num, text, sizeof(text));
      out_str(o, text);
      break;
    }
    case JV_STRING: {
      static const char hex[] = "0123456789abcdef";
      out_char(o, '"');
      for (uint16_t i = 0; i < v->len; i++) {
        unsigned char c = (unsigned char)v->str[i];
        switch (c) {
          case '"': out_str(o, "\\\""); break;
          case '\\': out_str(o, "\\\\"); break;
          case '\b': out_str(o, "\\b"); break;
          case '\f': out_str(o, "\\f"); break;
          case '\n': out_str(o, "\\n"); break;
          case '\r': out_str(o, "\\r"); break;
          case '\t': out_str(o, "\\t"); break;
          default:
            if (c < 0x20) {
              out_str(o, "\\u00");
              out_char(o, hex[c >> 4]);
              out_char(o, hex[c & 15]);
            } else
              out_char(o, (char)c);
        }
      }
      out_char(o, '"');
      break;
    }
    case JV_ARRAY:
      out_char(o, '[');
      for (uint16_t i = 0; i < v->count; i++) {
        if (i) out_char(o, ',');
        stringify(pool, &pool->nodes[v->first + i], o);
      }
      out_char(o, ']');
      break;
    case JV_OBJECT:
      out_char(o, '{');
      for (uint16_t i = 0; i + 1 < v->count; i += 2) {
        if (i) out_char(o, ',');
        stringify(pool, &pool->nodes[v->first + i], o);
        out_char(o, ':');
        stringify(pool, &pool->nodes[v->first + i + 1], o);
      }
      out_char(o, '}');
      break;
  }
}

int jv_stringify(const JvPool *pool, const JVal *v, char *out, size_t cap) {
  if (v->type == JV_UNDEFINED) {
    if (cap) out[0] = 0;
    return -1;
  }
  Out o = {out, cap, 0};
  stringify(pool, v, &o);
  if (cap) out[o.n < cap ? o.n : cap - 1] = 0;
  return (int)o.n;
}
