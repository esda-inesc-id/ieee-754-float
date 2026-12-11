// Posits (-DFAM_POSIT) and takums (-DFAM_TAKUM): the operations on Float's raw cores
// (posit_core_*, takum_core_*) against the libraries' own (positlib: exact quire, one
// rounding; takumlib: exact accumulator, one rounding), bit for bit; sqrt against the exact
// root rounded once (MPFR, the library's rounding) and against the double root rounded (what
// the current C++ number types do); fma against the library's fma and the exact a*b + c.
//
// fam_check ex DW P A0 A1     every b for a in [A0, A1), and sqrt of a  (P: posit es; takum: 0)
// fam_check rnd DW P N SEED   N random pairs (specials, extremes, near pairs)
// fam_check fma DW P N SEED   N random triples
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ieee754_model.h"
#include "exact.h"

static int dw, es;
static long mism, mism_sq, mism_sqd, mism_fma, mism_fmal, cnt;

#ifdef FAM_POSIT
#include "positlib.h"
#include "posit_core.h"
typedef int64_t word;
static word sext(uint64_t c) { return (word)(c << (64 - dw)) >> (64 - dw); }
#define NARW sext((uint64_t)1 << (dw - 1))
#define ONEW ((word)1 << (dw - 2))
static word L_add(word a, word b) { return posit_add_(a, b, dw, es); }
static word L_sub(word a, word b) { return posit_sub_(a, b, dw, es); }
static word L_mul(word a, word b) { return posit_mul_(a, b, dw, es); }
static word L_div(word a, word b) { return posit_div_(a, b, dw, es); }
static word L_fma(word a, word b, word c) { return posit_fma_(a, b, c, dw, es); }
static word C_add(word a, word b) { return posit_core_add_(a, b, dw, es); }
static word C_sub(word a, word b) { return posit_core_sub_(a, b, dw, es); }
static word C_mul(word a, word b) { return posit_core_mul_(a, b, dw, es); }
static word C_div(word a, word b) { return posit_core_div_(a, b, dw, es); }
static word C_sqrt(word a) { return posit_core_sqrt_(a, dw, es); }
static word C_fma(word a, word b, word c) { return posit_core_fma_(a, b, c, dw, es); }
static double to_d(word a) { return posit2double_(a, dw, es); }
static word from_d(double d) { return double2posit_(d, dw, es); }
// the exact value: -1 NaR
static int value(word a, mpfr_t x) {
  positUnpacked u = posit_unpack_(a, dw, es);
  if (u.nar) return -1;
  uint64_t lo = (uint64_t)u.sig, hi = (uint64_t)(u.sig >> 64);
  mpfr_set_ui(x, hi, MPFR_RNDN);
  mpfr_mul_2ui(x, x, 64, MPFR_RNDN);
  mpfr_add_ui(x, x, lo, MPFR_RNDN);
  mpfr_mul_2si(x, x, u.exp, MPFR_RNDN);
  if (u.sign) mpfr_neg(x, x, MPFR_RNDN);
  return 1;
}
static word round_exact(mpfr_t x, int inex) {
  if (mpfr_zero_p(x)) return 0;
  int sign, sticky;
  int64_t E;
  u128x sig;
  exact_split(x, 100, &sign, &E, &sig, &sticky);
  positUnpacked u = {0, (uint8_t)sign, (int32_t)(E - 99), sig, (uint8_t)(sticky | (inex != 0))};
  return posit_pack_(u, dw, es);
}
#else
#include "takumlib.h"
#include "takum_core.h"
typedef uint64_t word;
static word sext(uint64_t c) { return c & (dw == 64 ? ~0ull : (1ull << dw) - 1); }
#define NARW TAKUM_NAR(dw)
#define ONEW ((word)1 << (dw - 2))
static word L_add(word a, word b) { return takum_add(a, b, dw); }
static word L_sub(word a, word b) { return takum_sub(a, b, dw); }
static word L_mul(word a, word b) { return takum_mul(a, b, dw); }
static word L_div(word a, word b) { return takum_div(a, b, dw); }
static word L_fma(word a, word b, word c) { return takum_fma(a, b, c, dw); }
static word C_add(word a, word b) { return takum_core_add(a, b, dw); }
static word C_sub(word a, word b) { return takum_core_sub(a, b, dw); }
static word C_mul(word a, word b) { return takum_core_mul(a, b, dw); }
static word C_div(word a, word b) { return takum_core_div(a, b, dw); }
static word C_sqrt(word a) { return takum_core_sqrt(a, dw); }
static word C_fma(word a, word b, word c) { return takum_core_fma(a, b, c, dw); }
static double to_d(word a) { return takum_to_double(a, dw); }
static word from_d(double d) { return takum_from_double(d, dw); }
static int value(word a, mpfr_t x) {
  int s, c;
  uint64_t sig;
  int k = takum_unpack(a, dw, &s, &c, &sig);
  if (k == TAKUM_ISNAR) return -1;
  if (k == TAKUM_ZERO) {
    mpfr_set_zero(x, 1);
    return 0;
  }
  mpfr_set_ui(x, sig, MPFR_RNDN);
  mpfr_mul_2si(x, x, c - 63, MPFR_RNDN);
  if (s) mpfr_neg(x, x, MPFR_RNDN);
  return 1;
}
static word round_exact(mpfr_t x, int inex) {
  if (mpfr_zero_p(x)) return 0;
  int sign, sticky;
  int64_t E;
  u128x sig;
  exact_split(x, 64, &sign, &E, &sig, &sticky);
  return takum_round(sign, E, (uint64_t)sig, sticky | (inex != 0), dw);
}
#endif

static void report(const char *op, word a, word b, word n, word r, long *c) {
  if (n == r) return;
  if ((*c)++ < 10)
    printf("MISMATCH %s dw=%d p=%d a=%#llx b=%#llx new=%#llx ref=%#llx\n", op, dw, es, (unsigned long long)a,
           (unsigned long long)b, (unsigned long long)n, (unsigned long long)r);
}

static void pair(word a, word b) {
  report("add", a, b, C_add(a, b), L_add(a, b), &mism);
  report("sub", a, b, C_sub(a, b), L_sub(a, b), &mism);
  report("mul", a, b, C_mul(a, b), L_mul(a, b), &mism);
  report("div", a, b, C_div(a, b), L_div(a, b), &mism);
  cnt += 4;
}

static mpfr_t X, Y, Z, R;

static void sq(word a) {
  word n = C_sqrt(a), r;
  int k = value(a, X);
  if (k < 0 || mpfr_sgn(X) < 0) r = NARW;
  else {
    int inex = mpfr_sqrt(R, X, MPFR_RNDZ);
    r = round_exact(R, inex);
  }
  report("sqrt-exact", a, 0, n, r, &mism_sq);
  report("sqrt-double", a, 0, n, from_d(sqrt(to_d(a))), &mism_sqd);
  cnt++;
}

static word operand(void) {
  uint64_t r = xrnd();
  word maxpos = (word)(((uint64_t)1 << (dw - 1)) - 1);
  switch (r & 15) {
    case 0: {
      word sp[8] = {0, NARW, maxpos, sext(-(int64_t)maxpos), 1, sext((uint64_t)-1), ONEW, sext(-(int64_t)ONEW)};
      return sp[(r >> 4) & 7];
    }
    case 1: return sext((r >> 8) & 255);
    case 2: return sext(maxpos - ((r >> 8) & 255));
    case 3: return sext(ONEW + ((r >> 8) & 1023) - 512);
    default: return sext(xrnd());
  }
}

int main(int argc, char **argv) {
  if (argc < 6) return 2;
  dw = atoi(argv[2]);
  es = atoi(argv[3]);
  mpfr_inits2(1024, X, Y, Z, R, (mpfr_ptr)0);
  if (!strcmp(argv[1], "ex")) {
    uint64_t a0 = strtoull(argv[4], 0, 0), a1 = strtoull(argv[5], 0, 0);
    for (uint64_t ac = a0; ac < a1; ac++) {
      word a = sext(ac);
      for (uint64_t bc = 0; bc < (1ull << dw); bc++) pair(a, sext(bc));
      sq(a);
    }
  } else if (!strcmp(argv[1], "rnd")) {
    long n = atol(argv[4]);
    xseed(strtoull(argv[5], 0, 0));
    for (long i = 0; i < n; i++) {
      word a = operand(), b = (xrnd() & 7) == 0 ? sext(a ^ (xrnd() & 255)) : operand();
      pair(a, b);
      if ((i & 7) == 0) sq(a);
    }
  } else if (!strcmp(argv[1], "fma")) {
    long n = atol(argv[4]);
    xseed(strtoull(argv[5], 0, 0));
    for (long i = 0; i < n; i++) {
      word a = operand(), b = operand(), c = operand();
      if ((i & 3) == 0) c = sext((uint64_t)(-(int64_t)C_mul(a, b)) + xrnd() % 5 - 2);  // near -a*b
      word f = C_fma(a, b, c), r;
      int ka = value(a, X), kb = value(b, Y), kc = value(c, Z);
      if (ka < 0 || kb < 0 || kc < 0) r = NARW;
      else {
        int inex = mpfr_fma(R, X, Y, Z, MPFR_RNDZ);
        r = round_exact(R, inex);
      }
      report("fma-exact", a, b, f, r, &mism_fma);
      report("fma-lib", a, b, f, L_fma(a, b, c), &mism_fmal);
      cnt++;
    }
  }
  printf("RESULT %s dw=%d p=%d %s: %ld ops, %ld mismatches (sqrt vs exact %ld, sqrt vs double %ld, fma vs exact %ld, fma vs lib %ld)\n",
         argv[1], dw, es, argv[4], cnt, mism, mism_sq, mism_sqd, mism_fma, mism_fmal);
  return 0;
}
