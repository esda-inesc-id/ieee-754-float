// Writes random fcvt vectors ("a result flags", hex, as TestFloat's) with the model's result
// and exception flags, for the RTL testbench. funct is fcvt's: 0 i32 to float, 1 u32 to
// float, 2 float to i32, 3 float to u32. Integers have random magnitudes (a random number of
// leading zeros or ones); floats have exponents mostly around the integers' range, where the
// rounding, the saturation and the ties are, and are otherwise any encoding.
// usage: cvt_vectors <data_w> <exp_w> <funct> <rounding mode 0..4> <count>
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
  if (argc != 6) {
    fprintf(stderr, "usage: cvt_vectors <data_w> <exp_w> <funct> <mode> <count>\n");
    return 1;
  }
  int dw = atoi(argv[1]), ew = atoi(argv[2]), funct = atoi(argv[3]);
  long count = atol(argv[5]);
  if (!ieee754_format_ok(dw, ew) || funct < 0 || funct > 3) {
    fprintf(stderr, "cvt_vectors: unsupported format or funct\n");
    return 1;
  }
  ieee754_set_rounding(atoi(argv[4]));
  int fw = dw - 1 - ew, bias = (1 << (ew - 1)) - 1;
  int digits = (dw + 3) / 4, in_digits = funct < 2 ? 8 : digits, out_digits = funct < 2 ? digits : 8;
  for (long i = 0; i < count; i++) {
    uint64_t a;
    if (funct < 2) {
      // 0 to 32 significant bits, of either sign
      int bits = (int)(next() % 33);
      a = bits ? next() >> (64 - bits) : 0;
      if (next() & 1) a = ~a;
      a &= 0xffffffffull;
    } else {
      a = next() & (dw == 64 ? ~0ull : (1ull << dw) - 1);
      if (next() % 8) {
        // an exponent from 2**-3 to 2**34, and in one of four cases a short fraction (ties)
        uint64_t e = (uint64_t)(bias - 3 + (int)(next() % 38));
        a = (a & ~(((1ull << ew) - 1) << fw)) | e << fw;
        if (!(next() % 4)) a &= ~((1ull << fw) - 1) | ((1ull << fw) - 1) << (fw > 40 ? fw - 8 : fw / 2);
      }
    }
    ieee754_clear_flags();
    uint64_t r = funct < 2 ? ieee754_from_int(a, funct & 1, 32, dw, ew)
                           : ieee754_to_int(a, funct & 1, 32, dw, ew);
    printf("%0*llx %0*llx %02x\n", in_digits, (unsigned long long)a, out_digits,
           (unsigned long long)r, ieee754_get_flags());
  }
  return 0;
}
