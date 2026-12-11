// PT-Float: the operations on Float's raw cores (ptfloat3_core_*) against the library's own
// (ptfloat3_add_sub, _mul_, _div_ + pack), bit for bit with the overflow, underflow and
// div_by_zero flags; sqrt against the exact root rounded once (MPFR, pack) and against the
// Ptfloat3 class's sqrt (the double root rounded); fma against the exact a*b + c rounded once.
//
// ptf_check ex DW M A0 A1      every b for a in [A0, A1) (codes), and sqrt of a
// ptf_check rnd DW M N SEED    N random pairs (specials, extremes, near pairs)
// ptf_check fma DW M N SEED    N random triples
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ieee754_model.h"
#include "iob_ptfloat3.h"
#include "ptfloat3_core.h"
#include "exact.h"

static int dw, m;
static long mism, mism_sq, mism_sqd, mism_fma, cnt;

static ptfloat3 sext(uint64_t c) { return (ptfloat3)(c << (64 - dw)) >> (64 - dw); }

// the exact value of a code
static int value(ptfloat3 a, mpfr_t x) {
  ptfloat3Unpacked u = ptfloat3_unpack_(a, dw, m);
  if (!u.sig) {
    mpfr_set_zero(x, 1);
    return u.sign ? -1 : 0;  // -1: NaR
  }
  uint64_t lo = (uint64_t)u.sig, hi = (uint64_t)((unsigned __int128)u.sig >> 64);
  mpfr_set_ui(x, hi, MPFR_RNDN);
  mpfr_mul_2ui(x, x, 64, MPFR_RNDN);
  mpfr_add_ui(x, x, lo, MPFR_RNDN);
  mpfr_mul_2si(x, x, u.exp - (SIG_MAX_W(dw, m) - 1), MPFR_RNDN);
  if (u.sign) mpfr_neg(x, x, MPFR_RNDN);
  return 1;
}

// the exact x rounded once by pack
static ptfloat3 round_exact(mpfr_t x, int inex) {
  if (mpfr_zero_p(x)) return 0;
  int sign, sticky;
  int64_t E;
  u128x sig;
  int P = RES_MAX_W(dw, m) - 1;
  exact_split(x, P, &sign, &E, &sig, &sticky);
  sticky |= inex != 0;
  ptfloat3Unpacked u;
  u.sign = sign;
  u.exp = E;
  u.sig = (sig << 1) | (u128x)sticky;
  // the library's range handling (as core_result and the operations): saturation above,
  // a significand shifted to EXP_MIN below it, zero far below
  if (u.exp > EXP_MAX(dw, m)) {
    u.exp = EXP_MAX(dw, m);
    u.sig = SIG_SAT(dw, m);
  } else if (u.exp < EXP_MIN(dw, m) - (TRUNC_FMT(dw, m) ? 1 : SIG_MIN_W(dw, m))) {
    return 0;
  } else if (u.exp < EXP_MIN(dw, m)) {
    int64_t sh = EXP_MIN(dw, m) - u.exp;
    int st = (u.sig & MASK(sh + 1)) != 0;
    u.sig = (u.sig >> sh) | (ptf_sig_t)st;
    u.exp = EXP_MIN(dw, m);
  }
  uint8_t o = 0, un = 0;
  return ptfloat3_pack_(u, &o, &un, dw, m);
}

static void report(const char *op, ptfloat3 a, ptfloat3 b, ptfloat3 n, ptfloat3 r, int fn, int fr, long *c) {
  if (n == r && fn == fr) return;
  if ((*c)++ < 10)
    printf("MISMATCH %s dw=%d m=%#x a=%#llx b=%#llx new=%#llx/%x ref=%#llx/%x\n", op, dw, m, (unsigned long long)a,
           (unsigned long long)b, (unsigned long long)n, fn, (unsigned long long)r, fr);
}

static void pair(ptfloat3 a, ptfloat3 b) {
  uint8_t o1, u1, z1, o2, u2, z2;
  ptfloat3 n, r;
  for (int op = 0; op < 2; op++) {
    o1 = u1 = o2 = u2 = 0;
    n = ptfloat3_core_add_(a, b, op, &o1, &u1, dw, m);
    r = op ? _ptfloat3_sub_(a, b, &o2, &u2, dw, m) : _ptfloat3_add_(a, b, &o2, &u2, dw, m);
    report(op ? "sub" : "add", a, b, n, r, o1 | u1 << 1, o2 | u2 << 1, &mism);
  }
  o1 = u1 = o2 = u2 = 0;
  n = ptfloat3_core_mul_(a, b, &o1, &u1, dw, m);
  r = _ptfloat3_mul_(a, 0, b, 0, &o2, &u2, dw, m);
  report("mul", a, b, n, r, o1 | u1 << 1, o2 | u2 << 1, &mism);
  o1 = u1 = z1 = o2 = u2 = z2 = 0;
  n = ptfloat3_core_div_(a, b, &o1, &u1, &z1, dw, m);
  r = _ptfloat3_div_(a, 0, b, 0, &o2, &u2, &z2, dw, m);
  report("div", a, b, n, r, o1 | u1 << 1 | z1 << 2, o2 | u2 << 1 | z2 << 2, &mism);
  cnt += 4;
}

static mpfr_t X, Y, Z, R;

static void sq(ptfloat3 a) {
  uint8_t o = 0, u = 0;
  ptfloat3 n = ptfloat3_core_sqrt_(a, &o, &u, dw, m);
  int k = value(a, X);
  ptfloat3 r;
  if (k < 0 || mpfr_sgn(X) < 0) r = (ptfloat3)((uint64_t)-1 << (dw - 1));  // NaR
  else {
    int inex = mpfr_sqrt(R, X, MPFR_RNDZ);  // truncated, inexact: a sticky bit
    r = round_exact(R, inex);
  }
  report("sqrt-exact", a, 0, n, r, 0, 0, &mism_sq);
  // the Ptfloat3 class's sqrt: the double root, rounded
  ptfloat3 d = doubletoptfloat3_(sqrt(ptfloat3todouble_(a, dw, m)), dw, m);
  report("sqrt-class", a, 0, n, d, 0, 0, &mism_sqd);
  cnt++;
}

static ptfloat3 operand(void) {
  uint64_t r = xrnd();
  ptfloat3 maxpos = ((ptfloat3)1 << (dw - 1)) - 1;
  switch (r & 15) {
    case 0: {
      ptfloat3 sp[8] = {0, sext((uint64_t)1 << (dw - 1)), maxpos, -maxpos, 1, -1, _PTFLOAT3_ONE_(dw), -_PTFLOAT3_ONE_(dw)};
      return sp[(r >> 4) & 7];
    }
    case 1: return sext((r >> 8) & 255);                 // near minpos
    case 2: return sext(maxpos - ((r >> 8) & 255));      // near maxpos
    case 3: return sext(_PTFLOAT3_ONE_(dw) + ((r >> 8) & 1023) - 512);  // near 1
    default: return sext(xrnd());
  }
}

int main(int argc, char **argv) {
  if (argc < 6) return 2;
  dw = atoi(argv[2]);
  m = (int)strtol(argv[3], 0, 0);
  // references: sqrt and fma truncated at 512 bits with their inexact flag (a sticky bit),
  // then truncated to pack's input with a sticky bit
  mpfr_inits2(512, X, Y, Z, R, (mpfr_ptr)0);
  if (!strcmp(argv[1], "ex")) {
    uint64_t a0 = strtoull(argv[4], 0, 0), a1 = strtoull(argv[5], 0, 0);
    for (uint64_t ac = a0; ac < a1; ac++) {
      ptfloat3 a = sext(ac);
      for (uint64_t bc = 0; bc < (1ull << dw); bc++) pair(a, sext(bc));
      sq(a);
    }
  } else if (!strcmp(argv[1], "rnd")) {
    long n = atol(argv[4]);
    xseed(strtoull(argv[5], 0, 0));
    for (long i = 0; i < n; i++) {
      ptfloat3 a = operand(), b = (xrnd() & 7) == 0 ? sext(a ^ (xrnd() & 255)) : operand();
      pair(a, b);
      if ((i & 7) == 0) sq(a);
    }
  } else if (!strcmp(argv[1], "fma")) {
    long n = atol(argv[4]);
    xseed(strtoull(argv[5], 0, 0));
    for (long i = 0; i < n; i++) {
      ptfloat3 a = operand(), b = operand(), c = operand();
      if ((i & 3) == 0) {  // c near -a*b: cancellations
        uint8_t o, u;
        c = -ptfloat3_core_mul_(a, b, &o, &u, dw, m);
        c = sext(c + (int64_t)(xrnd() % 5) - 2);
      }
      uint8_t o = 0, u = 0;
      ptfloat3 f = ptfloat3_core_fma_(a, b, c, &o, &u, dw, m);
      int ka = value(a, X), kb = value(b, Y), kc = value(c, Z);
      ptfloat3 r;
      if (ka < 0 || kb < 0 || kc < 0) r = sext((uint64_t)1 << (dw - 1));
      else {
        int inex = mpfr_fma(R, X, Y, Z, MPFR_RNDZ);  // truncated, inexact: a sticky bit
        r = round_exact(R, inex);
      }
      report("fma", a, b, f, r, 0, 0, &mism_fma);
      cnt++;
    }
  }
  printf("RESULT %s dw=%d m=%#x %s: %ld ops, %ld mismatches (sqrt vs exact %ld, sqrt vs class double %ld, fma vs exact %ld)\n",
         argv[1], dw, m, argv[4], cnt, mism, mism_sq, mism_sqd, mism_fma);
  return 0;
}
