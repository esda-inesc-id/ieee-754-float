// Writes a*b + c vectors with the model's result and exception flags, as TestFloat mulAdd
// vectors ("a b c result flags", hex) for the RTL testbench. Without a count: every a*b + c
// of a small format (data_w <= 16); the model's ffma matches MPFR on these formats
// exhaustively (make fma-formats). With a count: that many random ones of any format,
// whose exponent fields are drawn so that zeros, subnormals, overflow, underflow,
// infinities and NaNs are frequent. The special values are those of the OCP format of
// that width (ieee754_special_of), as in the RTL.
// usage: fma_vectors <data_w> <exp_w> <rounding mode 0..4> [count]
// IEEE754_SUBNORMALS=0 in the environment: ffma with SUBNORMALS 0
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "ieee754_model.h"

static uint64_t rng = 0x9e3779b97f4a7c15ull;
static uint64_t next(void) {
  rng ^= rng << 13;
  rng ^= rng >> 7;
  rng ^= rng << 17;
  return rng;
}

// a random operand: random bits, with an exponent field near either end of its range or
// near the bias in three of four cases, so that products and sums reach every exception
static uint64_t operand(int dw, int ew) {
  int fw = dw - 1 - ew;
  uint64_t x = next() & (dw == 64 ? ~0ull : (1ull << dw) - 1);
  uint64_t emax = (1ull << ew) - 1, bias = emax >> 1, e;
  switch (next() % 8) {
    case 0: e = next() % 3; break;              // zero, subnormal, smallest normals
    case 1: e = emax - next() % 3; break;       // infinity or NaN, largest normals
    case 2: e = bias / 2 + next() % 4; break;   // small: products underflow
    case 3: e = bias + bias / 2 + next() % 4; break;  // large: products overflow
    case 4: e = bias - 2 + next() % 4; break;   // near 1: sums cancel
    case 5: x &= ~((1ull << fw) - 1) | (next() & 7); /* fall through */
    default: return x;
  }
  return (x & ~(emax << fw)) | (e & emax) << fw;
}

int main(int argc, char **argv) {
  if (argc != 4 && argc != 5) {
    fprintf(stderr, "usage: fma_vectors <data_w> <exp_w> <mode> [count]\n");
    return 1;
  }
  int dw = atoi(argv[1]), ew = atoi(argv[2]);
  long count = argc == 5 ? atol(argv[4]) : 0;
  if (dw < 4 || dw > (count ? 64 : 16)) {
    fprintf(stderr, "fma_vectors: data_w 4..16, or up to 64 with a count\n");
    return 1;
  }
  ieee754_set_rounding(atoi(argv[3]));
  ieee754_set_special(ieee754_special_of(dw, ew));
  // IEEE754_SUBNORMALS=0: the units with SUBNORMALS 0 (subnormals flushed)
  const char *sub = getenv("IEEE754_SUBNORMALS");
  if (sub) ieee754_set_subnormals(atoi(sub));
  int digits = (dw + 3) / 4;
  if (count) {
    for (long i = 0; i < count; i++) {
      uint64_t a = operand(dw, ew), b = operand(dw, ew), c = operand(dw, ew);
      ieee754_clear_flags();
      uint64_t r = ieee754_fma(a, b, c, dw, ew);
      printf("%0*llx %0*llx %0*llx %0*llx %02x\n", digits, (unsigned long long)a, digits,
             (unsigned long long)b, digits, (unsigned long long)c, digits,
             (unsigned long long)r, ieee754_get_flags());
    }
    return 0;
  }
  unsigned n = 1u << dw;
  for (unsigned a = 0; a < n; a++)
    for (unsigned b = 0; b < n; b++)
      for (unsigned c = 0; c < n; c++) {
        ieee754_clear_flags();
        unsigned r = (unsigned)ieee754_fma_w(a, b, c, dw, ew);
        printf("%0*x %0*x %0*x %0*x %02x\n", digits, a, digits, b, digits, c, digits, r,
               ieee754_get_flags());
      }
  return 0;
}
