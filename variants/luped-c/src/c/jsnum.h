#pragma once
// JavaScript's number formatting and parsing, exactly where the face's text
// depends on it, without the C library's float printf (the watch has none).
#include <stdbool.h>
#include <stddef.h>

double js_round(double x);  // Math.round
// Number.prototype.toFixed(digits) for digits 0..3, from x's exact binary value.
int js_to_fixed(double x, int digits, char *out, size_t cap);
// String(number): the shortest decimal that reads back as x.
int js_number_to_string(double x, char *out, size_t cap);
// Number(string); *ok is false when the result is NaN from bad text.
double js_parse_number(const char *s, size_t len, bool *ok);
