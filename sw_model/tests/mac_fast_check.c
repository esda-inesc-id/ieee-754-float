// The fmac model without its registers (ieee754_mac_set_fast) against the clocked one: streams
// of random lengths and operands (many near cancellation: a term the negated sum so far), the
// raw value read after every push (peek) and at the end (result), raw result for raw result,
// with the statistics; formats of both loops (one-cycle up to 16 bits), both accumulator words
// (128 and 256 bits), right guard bits 0 and 8, with and without subnormals, and each format
// also on the other loop (as the posit and takum units set it).
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "ieee754_model.h"

static uint64_t st = 0x9e3779b97f4a7c15ull;
static uint64_t rnd64(void) {
  st ^= st << 13;
  st ^= st >> 7;
  st ^= st << 17;
  return st;
}
static ieee754_u128 rnd128(void) { return ((ieee754_u128)rnd64() << 64) | rnd64(); }

static int same(unsigned f1, int s1, uint64_t e1, ieee754_u128 m1, unsigned f2, int s2, uint64_t e2, ieee754_u128 m2) {
  return f1 == f2 && s1 == s2 && e1 == e2 && m1 == m2;
}

int main(int argc, char **argv) {
  long streams = argc > 1 ? atol(argv[1]) : 20000;
  static const int fmts[][2] = {{8, 4}, {8, 5}, {6, 3}, {8, 3}, {16, 5}, {16, 8}, {12, 7}, {32, 8},
                                {37, 9}, {39, 11}, {40, 12}, {45, 15}, {64, 11}, {80, 15}, {128, 15}};
  long fails = 0, total = 0;
  for (unsigned k = 0; k < sizeof fmts / sizeof fmts[0]; k++) {
    int dw = fmts[k][0], ew = fmts[k][1];
    ieee754_u128 msk = dw == 128 ? ~(ieee754_u128)0 : (((ieee754_u128)1 << dw) - 1);
    long kf = 0, kn = 0;
    for (int cfg = 0; cfg < 8; cfg++) {
      int rg = cfg & 1 ? 8 : 0, sub = !(cfg & 2), other_loop = cfg & 4;
      ieee754_set_subnormals(sub);
      ieee754_mac *c = ieee754_mac_new(dw, ew, 0, rg), *f = ieee754_mac_new(dw, ew, 0, rg);
      if (!c) continue;
      if (other_loop) {
        ieee754_mac_set_loop1(c, dw > 16);
        ieee754_mac_set_loop1(f, dw > 16);
      }
      ieee754_mac_set_fast(f, 1);
      if (!sub) {
        ieee754_mac_set_subnormals(c, 0);
        ieee754_mac_set_subnormals(f, 0);
      }
      for (long i = 0; i < streams; i++) {
        int len = 1 + (int)(rnd64() % (i % 3 ? 6 : 40));
        int s1, s2;
        uint64_t e1, e2;
        ieee754_u128 m1, m2;
        unsigned f1, f2;
        ieee754_u128 one = (ieee754_u128)((1ull << (ew - 1)) - 1) << (dw - ew - 1);
        for (int j = 0; j < len; j++) {
          ieee754_u128 a = rnd128() & msk, b = rnd128() & msk;
          if (j && rnd64() % 3 == 0) {  // the negated sum so far, times 1
            f1 = ieee754_mac_peek_raw(c, &s1, &e1, &m1);
            a = ieee754_pack_raw(f1, s1, e1, m1, dw, ew) ^ ((ieee754_u128)1 << (dw - 1));
            a = (a + (rnd64() % 3) - 1) & msk;
            b = one;
          } else if (rnd64() % 2) {  // exponents near the middle
            ieee754_u128 frac = ((ieee754_u128)1 << (dw - ew - 1)) - 1;
            ieee754_u128 mid = (ieee754_u128)(((1ull << (ew - 1)) - 1) - 3 + rnd64() % 7) << (dw - ew - 1);
            a = (a & frac) | mid | (a & ((ieee754_u128)1 << (dw - 1)));
            b = (b & frac) | mid;
          }
          ieee754_mac_push_w(c, a, b);
          ieee754_mac_push_w(f, a, b);
          f1 = ieee754_mac_peek_raw(c, &s1, &e1, &m1);
          f2 = ieee754_mac_peek_raw(f, &s2, &e2, &m2);
          kn++;
          if (!same(f1, s1, e1, m1, f2, s2, e2, m2) && kf++ < 5)
            printf("dw %d ew %d rg %d sub %d: stream %ld push %d: clocked %u %d %llx %llx fast %u %d %llx %llx\n", dw,
                   ew, rg, sub, i, j, f1, s1, (unsigned long long)e1, (unsigned long long)m1, f2, s2,
                   (unsigned long long)e2, (unsigned long long)m2);
        }
        f1 = ieee754_mac_result_raw(c, &s1, &e1, &m1);
        f2 = ieee754_mac_result_raw(f, &s2, &e2, &m2);
        kn++;
        if (!same(f1, s1, e1, m1, f2, s2, e2, m2) && kf++ < 5) printf("dw %d ew %d: result differs\n", dw, ew);
      }
      long a1, l1, b1, a2, l2, b2;
      ieee754_mac_stats(c, &a1, &l1, &b1);
      ieee754_mac_stats(f, &a2, &l2, &b2);
      if ((a1 != a2 || l1 != l2 || b1 != b2) && kf++ < 5)
        printf("dw %d ew %d rg %d: stats %ld %ld %ld vs %ld %ld %ld\n", dw, ew, rg, a1, l1, b1, a2, l2, b2);
      ieee754_mac_free(c);
      ieee754_mac_free(f);
    }
    ieee754_set_subnormals(1);
    printf("mac_fast_check dw=%d ew=%d: %ld values, %ld mismatches\n", dw, ew, kn, kf);
    fails += kf;
    total += kn;
  }
  printf("mac_fast_check: %s (%ld values, %ld mismatches)\n", fails ? "FAIL" : "PASS", total, fails);
  return fails != 0;
}
