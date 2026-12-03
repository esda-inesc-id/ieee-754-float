// Writes random fmac product streams of one format for the RTL stream testbench
// (fmac/hw/sim/src/fmac_streams_tb.v) and the model's result of each, to check the RTL
// bit for bit. Half of the streams cancel: each product is followed later by its negation.
// One in 16 is long (128 to 255 products) with operands of the largest finite magnitude
// and one sign, so that the sum overflows the format, and in the small formats reaches
// the saturation of the accumulator's exponent (fmac_core1's XE); its last 16 products
// are random finite numbers, so that small products are aligned far below a large sum
// (the sticky bits).
// usage: mac_vectors <data_w> <exp_w> <rounding mode 0..4> <streams> <streams.tv> <expected>
// IEEE754_SUBNORMALS=0 in the environment: fmac with SUBNORMALS 0
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "ieee754_model.h"

static uint64_t rng = 0x2545f4914f6cdd1dull;
static uint64_t next(void) {
  rng ^= rng << 13;
  rng ^= rng >> 7;
  rng ^= rng << 17;
  return rng;
}

int main(int argc, char **argv) {
  if (argc != 7) {
    fprintf(stderr, "usage: mac_vectors <data_w> <exp_w> <mode> <streams> <streams.tv> <expected>\n");
    return 1;
  }
  int dw = atoi(argv[1]), ew = atoi(argv[2]), count = atoi(argv[4]);
  if (dw < 4 || dw > 64) {
    fprintf(stderr, "mac_vectors: data_w 4..64\n");
    return 1;
  }
  // the special values of the OCP format of that width, as in the RTL
  ieee754_set_special(ieee754_special_of(dw, ew));
  // IEEE754_SUBNORMALS=0: the units with SUBNORMALS 0 (subnormals flushed)
  const char *sub = getenv("IEEE754_SUBNORMALS");
  if (sub) ieee754_set_subnormals(atoi(sub));
  ieee754_mac *mac = ieee754_mac_new(dw, ew, 0, 0);
  FILE *tv = fopen(argv[5], "w"), *exp = fopen(argv[6], "w");
  if (!mac || !tv || !exp) {
    fprintf(stderr, "mac_vectors: cannot start\n");
    return 1;
  }
  ieee754_set_rounding(atoi(argv[3]));
  int digits = (dw + 3) / 4;
  uint64_t mask = dw == 64 ? ~0ull : (1ull << dw) - 1, sign = 1ull << (dw - 1);
  int fw = dw - 1 - ew, special = ieee754_special_of(dw, ew);
  // the largest exponent field of finite numbers: all ones without infinities
  uint64_t emax = (1ull << ew) - (special != IEEE754_SPECIAL_IEEE ? 1 : 2);
  uint64_t emask = ((1ull << ew) - 1) << fw, fall = (1ull << fw) - 1;
  // the largest finite magnitude: in FN, the all-ones fraction of the top exponent is NaN
  uint64_t big = emax << fw | (special == IEEE754_SPECIAL_FN ? fall - 1 : fall);
  uint64_t a[256], b[256];
  for (int s = 0; s < count; s++) {
    int n = 1 + (int)(next() % 32);
    if (s % 16 == 15) {
      n = 128 + (int)(next() % 128);
      uint64_t sa = next() & sign;
      for (int i = 0; i < n - 16; i++) a[i] = sa | big, b[i] = big;
      for (int i = n - 16; i < n; i++) {
        uint64_t *x[2] = {&a[i], &b[i]};
        for (int k = 0; k < 2; k++) {
          // no infinity or NaN: drawn again
          do *x[k] = next() & mask;
          while ((special == IEEE754_SPECIAL_IEEE && (*x[k] & emask) == emask) ||
                 (special == IEEE754_SPECIAL_FN && (*x[k] & (emask | fall)) == (emask | fall)));
        }
      }
    } else if (s % 2) {
      // cancellation: a product and, later, its negation
      int half = (n + 1) / 2;
      for (int i = 0; i < half; i++) a[i] = next() & mask, b[i] = next() & mask;
      for (int i = 0; i < half; i++) a[half + i] = a[i] ^ sign, b[half + i] = b[i];
      n = 2 * half;
    } else {
      for (int i = 0; i < n; i++) a[i] = next() & mask, b[i] = next() & mask;
    }
    fprintf(tv, "%d\n", n);
    for (int i = 0; i < n; i++) {
      fprintf(tv, "%0*llx %0*llx\n", digits, (unsigned long long)a[i], digits, (unsigned long long)b[i]);
      ieee754_mac_push(mac, a[i], b[i]);
    }
    fprintf(exp, "%0*llx\n", digits, (unsigned long long)ieee754_mac_result(mac));
  }
  ieee754_mac_free(mac);
  fclose(tv);
  fclose(exp);
  return 0;
}
