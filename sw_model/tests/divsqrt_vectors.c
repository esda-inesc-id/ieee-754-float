// Writes fdivsqrt vectors with the model's result and exception flags, as TestFloat's
// ("a b result flags" for div, "a result flags" for sqrt, hex), for the RTL testbench.
// With a count: that many random ones, whose exponent fields are drawn so that zeros,
// subnormals, overflow, underflow, infinities and NaNs are frequent; with count 0, every
// square root of the format (data_w <= 16).
// usage: divsqrt_vectors <data_w> <exp_w> <div|sqrt> <rounding mode 0..4> <count>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ieee754_model.h"

static uint64_t rng = 0x9e3779b97f4a7c15ull;
static uint64_t next(void) {
  rng ^= rng << 13;
  rng ^= rng >> 7;
  rng ^= rng << 17;
  return rng;
}

// a random operand, with an exponent field near either end of its range or near the bias in
// five of eight cases, and in one a short fraction (exact results and ties)
static uint64_t operand(int dw, int ew) {
  int fw = dw - 1 - ew;
  uint64_t x = next() & (dw == 64 ? ~0ull : (1ull << dw) - 1);
  uint64_t emax = (1ull << ew) - 1, bias = emax >> 1, e;
  switch (next() % 8) {
    case 0: e = next() % 3; break;                    // zero, subnormal, smallest normals
    case 1: e = emax - next() % 3; break;             // infinity or NaN, largest normals
    case 2: e = bias / 2 + next() % 4; break;         // small: quotients underflow
    case 3: e = bias + bias / 2 + next() % 4; break;  // large: quotients overflow
    case 4: e = bias - 2 + next() % 4; break;         // near 1
    case 5: x &= ~((1ull << fw) - 1) | (next() & 7); /* fall through */
    default: return x;
  }
  return (x & ~(emax << fw)) | (e & emax) << fw;
}

int main(int argc, char **argv) {
  if (argc != 6) {
    fprintf(stderr, "usage: divsqrt_vectors <data_w> <exp_w> <div|sqrt> <mode> <count>\n");
    return 1;
  }
  int dw = atoi(argv[1]), ew = atoi(argv[2]), sq = !strcmp(argv[3], "sqrt");
  long count = atol(argv[5]);
  if (!ieee754_format_ok(dw, ew) || (!count && (!sq || dw > 16))) {
    fprintf(stderr, "divsqrt_vectors: unsupported format, or count 0 without sqrt of <= 16 bits\n");
    return 1;
  }
  ieee754_set_rounding(atoi(argv[4]));
  int digits = (dw + 3) / 4;
  long n = count ? count : 1L << dw;
  for (long i = 0; i < n; i++) {
    uint64_t a = count ? operand(dw, ew) : (uint64_t)i, b = sq ? 0 : operand(dw, ew);
    ieee754_clear_flags();
    uint64_t r = sq ? ieee754_sqrt(a, dw, ew) : ieee754_div(a, b, dw, ew);
    if (sq)
      printf("%0*llx %0*llx %02x\n", digits, (unsigned long long)a, digits, (unsigned long long)r,
             ieee754_get_flags());
    else
      printf("%0*llx %0*llx %0*llx %02x\n", digits, (unsigned long long)a, digits,
             (unsigned long long)b, digits, (unsigned long long)r, ieee754_get_flags());
  }
  return 0;
}
