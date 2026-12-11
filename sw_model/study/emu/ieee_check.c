// IEEE: Float's add, sub, mul, div, sqrt (now pack_raw of the raw core ops) against the
// previous library (development 29f9aa5, symbols renamed old_*), bit for bit with the
// exception flags; and FP8 (no previous well-defined op: precision below 5 bits) against
// correctly rounded double results.
//
// ieee_check old DW EW A0 A1          exhaustive pairs, a in [A0, A1), RNE
// ieee_check oldrnd DW EW N SEED      N random pairs per rounding mode (5 modes)
// ieee_check ref DW EW KIND           FP8 exhaustive vs double reference (KIND 0 IEEE, 1 FN)
// ieee_check oldref DW EW KIND        the previous library vs the double reference (FP8)
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ieee754_model.h"

#define OLD(f) old_##f
uint64_t old_ieee754_add(uint64_t, uint64_t, int, int);
uint64_t old_ieee754_sub(uint64_t, uint64_t, int, int);
uint64_t old_ieee754_mul(uint64_t, uint64_t, int, int);
uint64_t old_ieee754_div(uint64_t, uint64_t, int, int);
uint64_t old_ieee754_sqrt(uint64_t, int, int);
unsigned old_ieee754_get_flags(void);
void old_ieee754_clear_flags(void);
void old_ieee754_set_rounding(int);
void old_ieee754_set_special(int);

static uint64_t rs = 88172645463325252ull;
static uint64_t rnd64(void) {
  rs ^= rs << 13;
  rs ^= rs >> 7;
  rs ^= rs << 17;
  return rs;
}

// a random operand: specials, extremes and neighbors of ties come with raised probability
static uint64_t operand(int dw, int ew) {
  uint64_t m = dw == 64 ? ~0ull : (1ull << dw) - 1, r = rnd64();
  int fw = dw - ew - 1;
  uint64_t emax = (1ull << ew) - 1;
  switch (r & 15) {
    case 0: return ((r >> 8) & 1) << (dw - 1) | emax << fw | ((r >> 9) & 3);  // inf, NaNs
    case 1: return ((r >> 8) & 1) << (dw - 1) | ((r >> 9) & ((1ull << fw) - 1));  // subnormals, 0
    case 2: return ((r >> 8) & 1) << (dw - 1) | (emax - 1) << fw | (~(r >> 9) & ((1ull << fw) - 1));  // near max
    case 3: return ((r >> 8) & 1) << (dw - 1) | ((r >> 9) % 3 + 1) << fw | ((r >> 12) & ((1ull << fw) - 1));  // near min normal
    default: return rnd64() & m;
  }
}

static long mism;
static void cmp(const char *op, int dw, uint64_t a, uint64_t b, uint64_t n, uint64_t o, unsigned fn, unsigned fo) {
  if (n == o && fn == fo) return;
  if (mism++ < 20)
    printf("MISMATCH %s dw=%d a=%#llx b=%#llx new=%#llx/%x old=%#llx/%x\n", op, dw, (unsigned long long)a,
           (unsigned long long)b, (unsigned long long)n, fn, (unsigned long long)o, fo);
}

#define RUN(op, expr_new, expr_old)          \
  do {                                       \
    ieee754_clear_flags();                   \
    old_ieee754_clear_flags();               \
    uint64_t n_ = expr_new;                  \
    uint64_t o_ = expr_old;                  \
    cmp(op, dw, a, b, n_, o_, ieee754_get_flags(), old_ieee754_get_flags()); \
  } while (0)

static void pair(int dw, int ew, uint64_t a, uint64_t b, long *count) {
  RUN("add", ieee754_add(a, b, dw, ew), old_ieee754_add(a, b, dw, ew));
  RUN("sub", ieee754_sub(a, b, dw, ew), old_ieee754_sub(a, b, dw, ew));
  RUN("mul", ieee754_mul(a, b, dw, ew), old_ieee754_mul(a, b, dw, ew));
  RUN("div", ieee754_div(a, b, dw, ew), old_ieee754_div(a, b, dw, ew));
  *count += 4;
}

// the format's value of a double result, correctly rounded once (RNE)
static uint64_t ref_of(double x, int dw, int ew) { return ieee754_from_double(x, dw, ew); }
static int is_nan(uint64_t v, int dw, int ew) { return isnan(ieee754_to_double(v, dw, ew)); }

int main(int argc, char **argv) {
  if (argc < 4) return 2;
  const char *mode = argv[1];
  int dw = atoi(argv[2]), ew = atoi(argv[3]);
  long count = 0;
  uint64_t lim = 1ull << dw;
  if (!strcmp(mode, "old")) {
    uint64_t a0 = strtoull(argv[4], 0, 0), a1 = strtoull(argv[5], 0, 0);
    for (uint64_t a = a0; a < a1; a++) {
      for (uint64_t b = 0; b < lim; b++) pair(dw, ew, a, b, &count);
      uint64_t b = 0;
      RUN("sqrt", ieee754_sqrt(a, dw, ew), old_ieee754_sqrt(a, dw, ew));
      count++;
    }
  } else if (!strcmp(mode, "oldrnd")) {
    long n = atol(argv[4]);
    rs ^= strtoull(argv[5], 0, 0) * 0x9e3779b97f4a7c15ull;
    for (int r = 0; r < 5; r++) {
      ieee754_set_rounding(r);
      old_ieee754_set_rounding(r);
      for (long i = 0; i < n; i++) {
        uint64_t a = operand(dw, ew), b = operand(dw, ew);
        pair(dw, ew, a, b, &count);
        RUN("sqrt", ieee754_sqrt(a, dw, ew), old_ieee754_sqrt(a, dw, ew));
        count++;
      }
    }
  } else if (!strcmp(mode, "ref") || !strcmp(mode, "oldref")) {
    int old = !strcmp(mode, "oldref");
    int kind = atoi(argv[4]);
    ieee754_set_special(kind);
    old_ieee754_set_special(kind);
    long bad[5] = {0};
    for (uint64_t a = 0; a < lim; a++) {
      double x = ieee754_to_double(a, dw, ew);
      for (uint64_t b = 0; b < lim; b++) {
        double y = ieee754_to_double(b, dw, ew);
        uint64_t r[4], e[4] = {ref_of(x + y, dw, ew), ref_of(x - y, dw, ew), ref_of(x * y, dw, ew), ref_of(x / y, dw, ew)};
        if (old) {
          r[0] = old_ieee754_add(a, b, dw, ew), r[1] = old_ieee754_sub(a, b, dw, ew);
          r[2] = old_ieee754_mul(a, b, dw, ew), r[3] = old_ieee754_div(a, b, dw, ew);
        } else {
          r[0] = ieee754_add(a, b, dw, ew), r[1] = ieee754_sub(a, b, dw, ew);
          r[2] = ieee754_mul(a, b, dw, ew), r[3] = ieee754_div(a, b, dw, ew);
        }
        for (int i = 0; i < 4; i++) {
          count++;
          int ok = r[i] == e[i] || (is_nan(r[i], dw, ew) && is_nan(e[i], dw, ew));
          if (!ok && bad[i]++ < 5)
            printf("MISMATCH %s op%d a=%#llx b=%#llx got=%#llx ref=%#llx\n", old ? "old" : "new", i,
                   (unsigned long long)a, (unsigned long long)b, (unsigned long long)r[i], (unsigned long long)e[i]);
        }
      }
      // sqrt: the new raw core (ieee754_sqrt checks ieee754_format_ok, precision >= 6)
      int s;
      uint64_t ex;
      ieee754_u128 mm;
      unsigned fl = ieee754_sqrt_raw(a, dw, ew, &s, &ex, &mm);
      uint64_t rq = old ? 0 : (uint64_t)ieee754_pack_raw(fl, s, ex, mm, dw, ew), eq = ref_of(sqrt(x), dw, ew);
      if (!old) {
        count++;
        int ok = rq == eq || (is_nan(rq, dw, ew) && is_nan(eq, dw, ew));
        if (!ok && bad[4]++ < 5)
          printf("MISMATCH new sqrt a=%#llx got=%#llx ref=%#llx\n", (unsigned long long)a, (unsigned long long)rq,
                 (unsigned long long)eq);
      }
    }
    mism = bad[0] + bad[1] + bad[2] + bad[3] + bad[4];
    printf("%s dw=%d ew=%d kind=%d: add %ld sub %ld mul %ld div %ld sqrt %ld mismatches\n", mode, dw, ew, kind,
           bad[0], bad[1], bad[2], bad[3], bad[4]);
  }
  printf("RESULT %s dw=%d ew=%d %s: %ld ops, %ld mismatches\n", mode, dw, ew, argc > 4 ? argv[4] : "", count, mism);
  return 0;
}
