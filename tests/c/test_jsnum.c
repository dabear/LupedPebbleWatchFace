// js_sqrt against the C library's correctly rounded sqrt, bit for bit.
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "jsnum.h"

static uint64_t bits(double x) {
  uint64_t b;
  memcpy(&b, &x, sizeof(b));
  return b;
}

static int check(double x) {
  double a = js_sqrt(x), b = sqrt(x);
  if (isnan(a) && isnan(b)) return 0;
  if (bits(a) != bits(b)) {
    fprintf(stderr, "js_sqrt(%.17g) = %.17g, sqrt = %.17g\n", x, a, b);
    return 1;
  }
  return 0;
}

int main(void) {
  int bad = 0;
  const double fixed[] = {0, -0.0, 1, 2, 4, 100, 169, 242, 128, 0.25, 1e-300, 5e-324, 2.2250738585072014e-308,
                          1.7976931348623157e308, -1, INFINITY, -INFINITY, NAN, 15.556349186104045, 3, 1e10, 7e-5};
  for (size_t i = 0; i < sizeof(fixed) / sizeof(fixed[0]); i++) bad += check(fixed[i]);
  srand(1);
  for (int i = 0; i < 2000000; i++) {
    uint64_t b = ((uint64_t)rand() << 42) ^ ((uint64_t)rand() << 21) ^ (uint64_t)rand();
    b &= 0x7fffffffffffffffull;
    double x;
    memcpy(&x, &b, sizeof(x));
    bad += check(x);
    bad += check((double)(rand() % 200000) / 7.0);
    if (bad > 10) break;
  }
  if (bad) return 1;
  puts("js_sqrt matches sqrt bit for bit");
  return 0;
}
