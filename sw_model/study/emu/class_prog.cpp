// The same small programs with J. Lopes's Ptfloat3 class (-DUSE_REF, ptfloat3.h of
// pt-float-3 code-tables, DATA_W and PTF_M) and with emu::Num<emu::Ptf<DATA_W, PTF_M, EMU_RG>>
// (EMU_RG: the MAC's right guard bits, default 8; Ptfloat3's: 0); each prints its results'
// codes and kinds, compared bit for bit: x += a*b and x += y (MAC streams), rounded products,
// quotients, sums and differences (kind 0), and results after x -= y (kind 1: Ptfloat3 rounds
// the difference and ends the stream, emu::Num accumulates -y in x's stream).
#include <stdint.h>
#include <stdio.h>
#ifdef USE_REF
#include "ptfloat3.h"
typedef Ptfloat3 F;
#define BITS(x) ((long long)(x).getvalue())
#define NAME "Ptfloat3"
#else
#include "ptfloat3_emu.h"
#ifndef EMU_RG
#define EMU_RG 8
#endif
typedef emu::Num<emu::Ptf<DATA_W, PTF_M, EMU_RG> > F;
#define BITS(x) ((long long)(x).v)
#define NAME "emu"
#endif

static uint64_t st = 0x1234567887654321ull;
static double rnd(double lo, double hi) {  // deterministic, the same in both builds
  st ^= st << 13;
  st ^= st >> 7;
  st ^= st << 17;
  return lo + (hi - lo) * (double)(st >> 11) / 9007199254740992.0;
}
static double rlog(void) {  // log-uniform magnitude in 2^[-6, 6], random sign
  double m = rnd(0, 1) < 0.5 ? -1 : 1;
  double e = (double)(int)rnd(-6, 7);
  double x = m * rnd(1, 2);
  for (; e > 0; e--) x *= 2;
  for (; e < 0; e++) x /= 2;
  return x;
}

#define N 64
static long long out[100000];
static int kind[100000];
static int nout;
#define OUTK(x, k) (kind[nout] = (k), out[nout++] = BITS(x))
#define OUT(x) OUTK(x, 0)

int main() {
  // on the heap, never freed: no static destruction after the stream tables'
  F *a = new F[N], *b = new F[N], *c = new F[N], *y = new F[N];
  for (int rep = 0; rep < 20; rep++) {
    for (int i = 0; i < N; i++) {
      a[i] = rlog();
      b[i] = rlog();
      c[i] = rlog();
      y[i] = rlog();
    }
    // 1. dot products of several lengths
    for (int n = 1; n <= N; n *= 2) {
      F s;
      s = 0.0;
      for (int i = 0; i < n; i++) s += a[i] * b[i];
      OUT(s);
    }
    // 2. axpy, three passes on the same y (streams persist on the elements)
    F alpha;
    alpha = rlog();
    for (int pass = 0; pass < 3; pass++)
      for (int i = 0; i < N; i++) y[i] += alpha * a[i];
    for (int i = 0; i < N; i++) OUT(y[i]);
    // 3. += chains: products, plain values, sums, reads in between
    F s, t;
    s = rlog();
    for (int i = 0; i < N; i++) {
      s += a[i] * b[i];
      if (i % 3 == 0) s += c[i];
      if (i % 5 == 0) {
        t = s;  // a read
        OUT(t);
      }
      if (i % 7 == 0) s += (a[i] + b[i]);
      if (i % 11 == 0) s += 2.0 * c[i];
    }
    OUT(s);
    // 4. a stream broken by -= and restarted
    s = 0.0;
    for (int i = 0; i < 16; i++) s += a[i] * b[i];
    s -= c[0];
    OUTK(s, 1);
    for (int i = 16; i < 32; i++) s += a[i] * b[i];
    OUTK(s, 1);
    // 5. expressions of rounded operations
    for (int i = 0; i + 3 < N; i++) {
      F r;
      r = (a[i] + b[i]) * c[i];
      OUT(r);
      r = a[i] / b[i] - c[i];
      OUT(r);
      r = (a[i] - b[i]) / (c[i] + y[i]);
      OUT(r);
      r = a[i] * b[i] * c[i];
      OUT(r);
      r = -a[i] * b[i];
      OUT(r);
      r = a[i] * b[i];
      r *= c[i];
      OUT(r);
      r /= a[i + 1];
      OUT(r);
      r -= b[i + 2];
      OUTK(r, 1);
      OUT(F(a[i] < b[i] ? 1.0 : 0.0));
    }
  }
  printf("%s DATA_W=%d PTF_M=%#x %d results\n", NAME, DATA_W, PTF_M, nout);
  for (int i = 0; i < nout; i++) printf("%d %d %llx\n", i, kind[i], out[i] & ((1ull << DATA_W) - 1));
  return 0;
}
