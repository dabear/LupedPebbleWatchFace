#pragma once
// An owned JavaScript value for the DATA fields the face keeps (glucose, delta,
// IOB, the host name, …): hosts may send numbers as strings, nulls or leave a
// field out, and the JavaScript treats each case its own way (String(),
// Number(), ==, ===, truthiness), so the C keeps the type.
#include <stdbool.h>
#include <stddef.h>
#include "jval.h"

#define VAL_TEXT 64

typedef struct {
  uint8_t type;  // JvType
  double num;    // JV_NUMBER, JV_BOOL (0/1)
  char text[VAL_TEXT];  // JV_STRING (cut to VAL_TEXT - 1 bytes); JV_ARRAY/JV_OBJECT: JSON text
} Val;

void val_undefined(Val *v);
void val_null(Val *v);
void val_number(Val *v, double n);
void val_string(Val *v, const char *s);
void val_from_json(Val *v, const JvPool *pool, const JVal *j);

bool val_nullish(const Val *v);             // v == null
bool val_truthy(const Val *v);              // Boolean(v)
double val_to_number(const Val *v);         // Number(v)
int val_to_string(const Val *v, char *out, size_t cap);  // String(v)
bool val_strict_equal(const Val *a, const Val *b);       // a === b
// JSON.stringify(v); -1 for undefined.
int val_json(const Val *v, char *out, size_t cap);
