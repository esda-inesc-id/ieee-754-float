// fma_raw without the pipeline against the fmac model's stream a*b, c*1.0: the same raw
// result (flags, sign, exponent, significand) and the same rounded results in every mode, on
// random operands (a quarter of them near cancellation: c = -(a*b) rounded, nudged), for
// formats of precision 5 to 30 (IEEE formats and the cores of other formats)
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "ieee754_model.h"

static uint64_t st = 88172645463325252ull;
static uint64_t rnd64(void) {
  st ^= st << 13;
  st ^= st >> 7;
  st ^= st << 17;
  return st;
}

int main(int argc, char **argv) {
  long n = argc > 1 ? atol(argv[1]) : 2000000;
  static const int fmts[][2] = {{16, 5}, {16, 8}, {32, 8}, {12, 5}, {20, 6}, {20, 8}, {37, 9}, {39, 11}, {40, 12}, {45, 15}, {60, 30}};
  long fails = 0, total = 0;
  for (unsigned k = 0; k < sizeof fmts / sizeof fmts[0]; k++) {
    int dw = fmts[k][0], ew = fmts[k][1];
    uint64_t msk = dw == 64 ? ~0ull : (1ull << dw) - 1;
    long kf = 0;
    for (long i = 0; i < n; i++) {
      uint64_t a = rnd64() & msk, b = rnd64() & msk, c = rnd64() & msk;
      if (i % 4 == 1) {  // c near -(a*b)
        int ps;
        uint64_t pe;
        ieee754_u128 pm;
        unsigned pf = ieee754_mul_raw(a, b, dw, ew, &ps, &pe, &pm);
        c = (uint64_t)ieee754_pack_raw(pf, ps, pe, pm, dw, ew) ^ (1ull << (dw - 1));
        c = (c + (rnd64() % 5) - 2) & msk;
      } else if (i % 4 == 2) {  // exponents close: a few bits of each
        uint64_t e = (rnd64() % 8) << (dw - ew - 1), mid = (1ull << (ew - 2)) << (dw - ew - 1);
        a = (a & ((1ull << (dw - ew - 1)) - 1)) | (mid + e) | (a & (1ull << (dw - 1)));
      }
      int s1, s2;
      uint64_t e1, e2;
      ieee754_u128 m1, m2;
      ieee754_fma_mac_only(0);
      unsigned f1 = ieee754_fma_raw(a, b, c, dw, ew, &s1, &e1, &m1);
      ieee754_fma_mac_only(1);
      unsigned f2 = ieee754_fma_raw(a, b, c, dw, ew, &s2, &e2, &m2);
      int bad = f1 != f2 || (!f1 && (m1 != m2 || (m1 && (s1 != s2 || e1 != e2))));
      for (int r = 0; r < 5 && !bad; r++) {
        ieee754_set_rounding(r);
        bad = ieee754_pack_raw(f1, s1, e1, m1, dw, ew) != ieee754_pack_raw(f2, s2, e2, m2, dw, ew);
      }
      ieee754_set_rounding(0);
      if (bad && kf++ < 5)
        printf("dw %d ew %d: a=%llx b=%llx c=%llx fast %u %d %llx %llx mac %u %d %llx %llx\n", dw, ew,
               (unsigned long long)a, (unsigned long long)b, (unsigned long long)c, f1, s1, (unsigned long long)e1,
               (unsigned long long)m1, f2, s2, (unsigned long long)e2, (unsigned long long)m2);
    }
    ieee754_fma_mac_only(0);
    printf("fma_fast_check dw=%d ew=%d: %ld cases, %ld mismatches\n", dw, ew, n, kf);
    fails += kf;
    total += n;
  }
  printf("fma_fast_check: %s (%ld cases, %ld mismatches)\n", fails ? "FAIL" : "PASS", total, fails);
  return fails != 0;
}
