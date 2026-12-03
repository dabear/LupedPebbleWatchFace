#pragma once
// A small JSON parser that accepts and rejects exactly what JSON.parse does,
// into a caller-provided node pool (no malloc). Array children are stored
// contiguously: nodes[first + k] for k < count. Object children are key and
// value nodes in turn (count = 2 × members).
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum { JV_UNDEFINED, JV_NULL, JV_BOOL, JV_NUMBER, JV_STRING, JV_ARRAY, JV_OBJECT } JvType;

typedef struct {
  uint8_t type;   // JvType
  double num;     // JV_NUMBER; JV_BOOL as 0/1
  const char *str;  // JV_STRING: unescaped, NUL-terminated, in the pool's strbuf
  uint16_t len;
  uint16_t first, count;
} JVal;

typedef struct {
  JVal *nodes;
  uint16_t cap, used;
  char *strbuf;
  uint16_t strcap, strused;
} JvPool;

bool jv_parse(JvPool *pool, const char *text, size_t len, JVal *root);
JVal jv_index(const JvPool *pool, const JVal *array, int i);  // values[i]
bool jv_truthy(const JVal *v);
bool jv_strict_equal(const JVal *a, const JVal *b);
// JSON.stringify(v); -1 for undefined.
int jv_stringify(const JvPool *pool, const JVal *v, char *out, size_t cap);
