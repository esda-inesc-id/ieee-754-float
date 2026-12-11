// emu::Num in every family: a few results, and the operators' semantics against the policies'
// operations called directly (random operands): c + a*b, a*b + c, a*b - c, c - a*b and
// fma(a, b, c) are the fused op; Num t = a*b and a*b used by itself the rounded product;
// x += a*b and x += y the MAC stream (value*1 for y) started from x's value; -= *= /= rounded.
#include <cstdio>
#include <cstdlib>

#include "emu_any.h"
#include "posit_emu.h"
#include "ptfloat3_emu.h"
#include "takum_emu.h"

static double rlog() {
  double x = (1 + rand() / (double)RAND_MAX) * (rand() & 1 ? -1 : 1);
  return ldexp(x, rand() % 13 - 6);
}

template <class P> long semantics(const char *name) {
  typedef emu::Num<P> F;
  typedef typename P::word W;
  long bad = 0, n = 0;
#define EXPECT(x, y)                                                                     \
  do {                                                                                   \
    n++;                                                                                 \
    if ((W)(x) != (W)(y) && bad++ < 5) printf("%s: %s gives %llx, expected %llx\n", name, #x, \
                                         (unsigned long long)(x), (unsigned long long)(y)); \
  } while (0)
  for (int i = 0; i < 20000; i++) {
    F a = rlog(), b = rlog(), c = rlog();
    EXPECT((c + a * b).v, P::fma(a.v, b.v, c.v));
    EXPECT((a * b + c).v, P::fma(a.v, b.v, c.v));
    EXPECT((a * b - c).v, P::fma(a.v, b.v, P::neg(c.v)));
    EXPECT((c - a * b).v, P::fma(P::neg(a.v), b.v, c.v));
    EXPECT(fma(a, b, c).v, P::fma(a.v, b.v, c.v));
    EXPECT((a * b + 0.5).v, P::fma(a.v, b.v, P::from_double(0.5)));
    F t = a * b;
    EXPECT(t.v, P::mul(a.v, b.v));
    t = a * b * c;
    EXPECT(t.v, P::mul(P::mul(a.v, b.v), c.v));
    EXPECT((a * b / c).v, P::div(P::mul(a.v, b.v), c.v));
    EXPECT(sqrt(a * a).v, P::sqrt(P::mul(a.v, a.v)));
    EXPECT((a + b - c).v, P::sub(P::add(a.v, b.v), c.v));
    // the MAC: x += a*b, x += y, from x's value; reads in between
    F x = c, y = a;
    ieee754_mac *m = P::mac_new();
    P::mac_push(m, c.v, P::one());
    for (int k = 0; k < 8; k++) {
      F p = rlog(), q = rlog();
      if (k % 3 == 2) {
        x += y;
        P::mac_push(m, y.v, P::one());
      } else {
        x += p * q;
        P::mac_push(m, p.v, q.v);
      }
      EXPECT(x.v, P::mac_value(m));
    }
    ieee754_mac_free(m);
    W v = x.v;
    x -= a;
    EXPECT(x.v, P::sub(v, a.v));
    v = x.v;
    x -= a * b;
    EXPECT(x.v, P::fma(P::neg(a.v), b.v, v));
    v = x.v;
    x *= b;
    EXPECT(x.v, P::mul(v, b.v));
    v = x.v;
    x /= c;
    EXPECT(x.v, P::div(v, c.v));
    // a new stream after a write
    m = P::mac_new();
    if (!P::is_zero(x.v)) P::mac_push(m, x.v, P::one());
    x += a * b;
    P::mac_push(m, a.v, b.v);
    EXPECT(x.v, P::mac_value(m));
    ieee754_mac_free(m);
  }
  printf("%-10s semantics: %ld checks, %ld mismatches\n", name, n, bad);
  return bad;
}

template <class F> void run(const char *name) {
  F a = 1.5, b = 2.25, c = -0.1, s = 0;
  F x[4] = {0.5, 1.25, -2.0, 3.0}, y[4] = {1.0, -0.75, 0.3, 2.5};
  for (int i = 0; i < 4; i++) s += x[i] * y[i];
  F f = a * b + c, g = c - a * b, h = sqrt(b), q = a / c;
  F t = a * b;
  printf("%-10s s=%.10g f=%.10g g=%.10g h=%.10g q=%.10g t=%.10g lt=%d\n", name, (double)s, (double)f, (double)g,
         (double)h, (double)q, (double)t, a < b);
}

int main() {
  run<emu::binary16>("binary16");
  run<emu::e4m3>("e4m3");
  run<emu::posit16>("posit16");
  run<emu::ptf16_3f>("ptf16.3f");
  run<emu::takum16>("takum16");
  emu::set_format(1, 16, 2);
  run<emu::Num<emu::Any> >("any p16");
  long bad = 0;
  bad += semantics<emu::Ieee<16, 5> >("binary16");
  bad += semantics<emu::Ieee<8, 4> >("e4m3");
  bad += semantics<emu::Ieee<32, 8> >("binary32");
  bad += semantics<emu::Posit<16, 2> >("posit16");
  bad += semantics<emu::Posit<32, 2> >("posit32");
  bad += semantics<emu::Ptf<16, 0x103> >("ptf16.3f");
  bad += semantics<emu::Ptf<32, 0x206> >("A32b");
  bad += semantics<emu::Takum<16> >("takum16");
  bad += semantics<emu::Any>("any p16");
  emu::set_format(4, 32, 0);
  bad += semantics<emu::Any>("any tk32");
  printf("emu_smoke: %s\n", bad ? "FAIL" : "PASS");
  return bad != 0;
}
