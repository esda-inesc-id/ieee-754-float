// The raw core operations (ieee754_*_raw, ieee754_pack_raw), part of make test:
//  - FP8 (E4M3 with the OCP special values, E5M2), precisions below the datapaths' (widened
//    and folded): every add, sub, mul and div pair and every square root against the double
//    result rounded once (exact for add, sub and mul; for div and sqrt double rounding is
//    innocuous, 53 >= 2p + 2);
//  - binary16, bfloat16 and binary32: ieee754_pack_raw of each raw op equals the op, and
//    the raw sign and significand follow the convention (one's complement when negative),
//    on random operands with specials;
//  - fma: ieee754_fma_raw rounded equals ieee754_fma.
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "ieee754_model.h"

static uint64_t rs = 88172645463325252ull;
static uint64_t rnd64(void) {
  rs ^= rs << 13;
  rs ^= rs >> 7;
  rs ^= rs << 17;
  return rs;
}

static int is_nan(uint64_t v, int dw, int ew) { return isnan(ieee754_to_double(v, dw, ew)); }

static long fp8(int dw, int ew, int kind) {
  long bad = 0;
  ieee754_set_special(kind);
  for (uint64_t a = 0; a < 256; a++) {
    double x = ieee754_to_double(a, dw, ew);
    for (uint64_t b = 0; b < 256; b++) {
      double y = ieee754_to_double(b, dw, ew);
      uint64_t r[4] = {ieee754_add(a, b, dw, ew), ieee754_sub(a, b, dw, ew), ieee754_mul(a, b, dw, ew),
                       ieee754_div(a, b, dw, ew)};
      double e[4] = {x + y, x - y, x * y, x / y};
      for (int i = 0; i < 4; i++) {
        uint64_t ref = ieee754_from_double(e[i], dw, ew);
        if (r[i] != ref && !(is_nan(r[i], dw, ew) && is_nan(ref, dw, ew)) && bad++ < 5)
          printf("FP8 E%dM%d op %d: %#llx, %#llx gives %#llx, expected %#llx\n", ew, dw - ew - 1, i,
                 (unsigned long long)a, (unsigned long long)b, (unsigned long long)r[i], (unsigned long long)ref);
      }
    }
    int s;
    uint64_t ex;
    ieee754_u128 m;
    unsigned f = ieee754_sqrt_raw(a, dw, ew, &s, &ex, &m);
    uint64_t q = (uint64_t)ieee754_pack_raw(f, s, ex, m, dw, ew), ref = ieee754_from_double(sqrt(x), dw, ew);
    if (q != ref && !(is_nan(q, dw, ew) && is_nan(ref, dw, ew)) && bad++ < 5)
      printf("FP8 E%dM%d sqrt %#llx gives %#llx, expected %#llx\n", ew, dw - ew - 1, (unsigned long long)a,
             (unsigned long long)q, (unsigned long long)ref);
  }
  ieee754_set_special(IEEE754_SPECIAL_IEEE);
  return bad;
}

static uint64_t operand(int dw, int ew) {
  uint64_t r = rnd64(), m = (1ull << dw) - 1;
  int fw = dw - ew - 1;
  uint64_t emax = (1ull << ew) - 1;
  switch (r & 7) {
    case 0: return ((r >> 8) & 1) << (dw - 1) | emax << fw | ((r >> 9) & 3);      // inf, NaNs
    case 1: return ((r >> 8) & 1) << (dw - 1) | ((r >> 9) & ((1ull << fw) - 1));  // subnormals, zeros
    default: return rnd64() & m;
  }
}

typedef unsigned (*raw2)(ieee754_u128, ieee754_u128, int, int, int *, uint64_t *, ieee754_u128 *);
typedef uint64_t (*op2)(uint64_t, uint64_t, int, int);

static long packed(int dw, int ew, long n) {
  raw2 raws[4] = {ieee754_add_raw, ieee754_sub_raw, ieee754_mul_raw, ieee754_div_raw};
  op2 ops[4] = {ieee754_add, ieee754_sub, ieee754_mul, ieee754_div};
  long bad = 0;
  int pw = dw - ew + 3;
  for (long i = 0; i < n; i++) {
    uint64_t a = operand(dw, ew), b = operand(dw, ew), c = operand(dw, ew);
    for (int k = 0; k < 6; k++) {
      int s;
      uint64_t e, ref;
      ieee754_u128 m;
      unsigned f;
      if (k < 4) f = raws[k](a, b, dw, ew, &s, &e, &m), ref = ops[k](a, b, dw, ew);
      else if (k == 4) f = ieee754_sqrt_raw(a, dw, ew, &s, &e, &m), ref = ieee754_sqrt(a, dw, ew);
      else f = ieee754_fma_raw(a, b, c, dw, ew, &s, &e, &m), ref = ieee754_fma(a, b, c, dw, ew);
      uint64_t r = (uint64_t)ieee754_pack_raw(f, s, e, m, dw, ew);
      // a number's significand: below 2^(precision + 3), nonzero when negative (two's
      // complement); with special flags the other outputs have no meaning
      int conv = f || ((m >> pw) == 0 && (!s || m != 0));
      if ((r != ref || !conv) && bad++ < 5)
        printf("dw %d ew %d op %d: %#llx, %#llx: raw rounds to %#llx, op gives %#llx (flags %x sign %d)\n", dw, ew, k,
               (unsigned long long)a, (unsigned long long)b, (unsigned long long)r, (unsigned long long)ref, f, s);
    }
  }
  return bad;
}

int main(void) {
  long bad = fp8(8, 4, IEEE754_SPECIAL_FN) + fp8(8, 5, IEEE754_SPECIAL_IEEE) + fp8(8, 4, IEEE754_SPECIAL_IEEE);
  bad += packed(16, 5, 200000) + packed(16, 8, 200000) + packed(32, 8, 200000);
  printf("raw_check: %s (%ld failures)\n", bad ? "FAIL" : "PASS", bad);
  return bad != 0;
}
