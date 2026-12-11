// Exact references with MPFR: a real value x (exact in an mpfr_t) as its sign, the
// exponent E of its leading bit, its first P bits (sig, leading bit at P-1, truncated) and a
// sticky bit for the rest; every family's pack rounds that once.
#ifndef EXACT_H
#define EXACT_H
#include <gmp.h>
#include <mpfr.h>
#include <stdint.h>

typedef unsigned __int128 u128x;

static uint64_t xs_state = 88172645463325252ull;
static uint64_t xrnd(void) {
  xs_state ^= xs_state << 13;
  xs_state ^= xs_state >> 7;
  xs_state ^= xs_state << 17;
  return xs_state;
}
static void xseed(uint64_t s) { xs_state ^= s * 0x9e3779b97f4a7c15ull; if (!xs_state) xs_state = 1; }

// x nonzero: sign, E (x = 1.xxx 2^E), sig (P bits, P <= 126), sticky
static void exact_split(mpfr_t x, int P, int *sign, int64_t *E, u128x *sig, int *sticky) {
  mpfr_t t;
  mpfr_init2(t, P);
  *sign = mpfr_signbit(x) != 0;
  int inex = mpfr_set(t, x, MPFR_RNDZ);
  *sticky = inex != 0;
  mpfr_abs(t, t, MPFR_RNDN);
  *E = mpfr_get_exp(t) - 1;  // mpfr: t = 0.1xxx 2^exp
  // the P-bit integer significand
  mpz_t z;
  mpz_init(z);
  mpfr_exp_t e = mpfr_get_z_2exp(z, t);  // t = z 2^e, z has at most P bits
  (void)e;
  // normalize z to exactly P bits
  size_t bits = mpz_sizeinbase(z, 2);
  if (bits < (size_t)P) mpz_mul_2exp(z, z, P - bits);
  u128x v = 0;
  size_t cnt;
  uint64_t w[2] = {0, 0};
  mpz_export(w, &cnt, -1, 8, 0, 0, z);
  v = ((u128x)w[1] << 64) | w[0];
  *sig = v;
  mpz_clear(z);
  mpfr_clear(t);
}

// a 64-bit-or-less double value set exactly
static void exact_d(mpfr_t x, double d) { mpfr_set_d(x, d, MPFR_RNDN); }

#endif
