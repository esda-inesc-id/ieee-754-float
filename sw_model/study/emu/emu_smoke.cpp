// emu::Num in every family: a few results, and the operators' semantics against the policies'
// operations called directly (random operands): c + a*b, a*b + c, a*b - c, c - a*b and
// fma(a, b, c) are the fused op; other sums with products (a*b + c*d, a*b + c + d, ...) one
// MAC stream; Num t = a*b and a*b used by itself the rounded product; auto p = a*b and
// Num p = a*b (and named sums) the same results; x += and x -= of products, values and sums
// x's MAC stream (value*1 for y) started from x's value; *= /= rounded.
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

// a fresh stream of the policy's MAC: the terms, rounded once
template <class P> struct Ref {
  typedef typename P::word W;
  ieee754_mac *m;
  Ref() : m(P::mac_new()) {}
  ~Ref() { ieee754_mac_free(m); }
  Ref &t(W a, W b) {
    P::mac_push(m, a, b);
    return *this;
  }
  Ref &v(W a) { return t(a, P::one()); }
  W val() { return P::mac_value(m); }
};

template <class P> long semantics(const char *name) {
  typedef emu::Num<P> F;
  typedef typename P::word W;
  long bad = 0, n = 0;
#define EXPECT(x, y)                                                                                     \
  do {                                                                                                   \
    W x_ = (x), y_ = (y);                                                                                \
    n++;                                                                                                 \
    if (x_ != y_ && bad++ < 5)                                                                           \
      printf("%s: %s gives %llx, expected %llx\n", name, #x, (unsigned long long)x_, (unsigned long long)y_); \
  } while (0)
  for (int i = 0; i < 20000; i++) {
    F a = rlog(), b = rlog(), c = rlog(), d = rlog(), e = rlog();
    W nc = P::neg(c.v);
    // one product and one value: the fused multiply-add
    EXPECT(F(c + a * b).v, P::fma(a.v, b.v, c.v));
    EXPECT(F(a * b + c).v, P::fma(a.v, b.v, c.v));
    EXPECT(F(a * b - c).v, P::fma(a.v, b.v, nc));
    EXPECT(F(c - a * b).v, P::fma(P::neg(a.v), b.v, c.v));
    EXPECT(fma(a, b, c).v, P::fma(a.v, b.v, c.v));
    EXPECT(F(a * b + 0.5).v, P::fma(a.v, b.v, P::from_double(0.5)));
    // other sums with a product: one MAC stream, terms in order
    EXPECT(F(a * b + c * d).v, Ref<P>().t(a.v, b.v).t(c.v, d.v).val());
    EXPECT(F(a * b - c * d).v, Ref<P>().t(a.v, b.v).t(nc, d.v).val());
    EXPECT(F(a * b + c * d + e).v, Ref<P>().t(a.v, b.v).t(c.v, d.v).v(e.v).val());
    EXPECT(F(a * b + c + d).v, Ref<P>().t(a.v, b.v).v(c.v).v(d.v).val());
    EXPECT(F(e - a * b - c * d).v, Ref<P>().v(e.v).t(P::neg(a.v), b.v).t(nc, d.v).val());
    EXPECT(F(e - (a * b + c * d)).v, Ref<P>().v(e.v).t(P::neg(a.v), b.v).t(nc, d.v).val());
    EXPECT(F(a * b + c * d + e * a + b * c).v, Ref<P>().t(a.v, b.v).t(c.v, d.v).t(e.v, a.v).t(b.v, c.v).val());
    EXPECT(F(-(a * b) + c * d).v, Ref<P>().t(P::neg(a.v), b.v).t(c.v, d.v).val());
    // a value plus a value: rounded, then fused
    EXPECT(F(a + b + c * d).v, P::fma(c.v, d.v, P::add(a.v, b.v)));
    // a product by itself: rounded
    F t = a * b;
    EXPECT(t.v, P::mul(a.v, b.v));
    t = a * b * c;
    EXPECT(t.v, P::mul(P::mul(a.v, b.v), c.v));
    EXPECT(F(a * b / c).v, P::div(P::mul(a.v, b.v), c.v));
    EXPECT(sqrt(a * a).v, P::sqrt(P::mul(a.v, a.v)));
    EXPECT(F(a + b - c).v, P::sub(P::add(a.v, b.v), c.v));
    // named pending values: auto and the type give the same results
    {
      auto p = a * b;
      F q = a * b;
      F y1 = c + p, y2 = c + q;
      EXPECT(y1.v, y2.v);
      EXPECT(y1.v, P::add(c.v, P::mul(a.v, b.v)));
      EXPECT(F(p * d).v, F(q * d).v);
      EXPECT(F(p - d).v, F(q - d).v);
      EXPECT(F(d - p).v, F(d - q).v);
      EXPECT(F(-p).v, F(-q).v);
      EXPECT(F(p + c * d).v, F(q + c * d).v);
      EXPECT(F(c * d + p).v, F(c * d + q).v);
      auto s = a * b + c;
      F r = a * b + c;
      EXPECT(F(s + d).v, F(r + d).v);
      EXPECT(F(s * d).v, F(r * d).v);
      EXPECT(F(d - s).v, F(d - r).v);
      auto u = a * b + c * d;
      F w = a * b + c * d;
      EXPECT(F(e + u).v, F(e + w).v);
      F x1 = e, x2 = e;
      x1 += p;
      x2 += q;
      EXPECT(x1.v, x2.v);
      x1 -= s;
      x2 -= r;
      EXPECT(x1.v, x2.v);
    }
    // the MAC: x += and x -= of products, values and sums, from x's value; reads in between
    F x = c, y = a;
    ieee754_mac *m = P::mac_new();
    P::mac_push(m, c.v, P::one());
    for (int k = 0; k < 10; k++) {
      F p = rlog(), q = rlog();
      switch (k % 5) {
        case 0:
          x += p * q;
          P::mac_push(m, p.v, q.v);
          break;
        case 1:
          x -= p * q;
          P::mac_push(m, P::neg(p.v), q.v);
          break;
        case 2:
          x += y;
          P::mac_push(m, y.v, P::one());
          break;
        case 3:
          x -= y;
          P::mac_push(m, P::neg(y.v), P::one());
          break;
        default:
          x += p * q + y * p;
          P::mac_push(m, p.v, q.v);
          P::mac_push(m, y.v, p.v);
      }
      EXPECT(x.v, P::mac_value(m));
    }
    ieee754_mac_free(m);
    W v = x.v;
    x *= b;
    EXPECT(x.v, P::mul(v, b.v));
    v = x.v;
    x /= c;
    EXPECT(x.v, P::div(v, c.v));
    // a new stream after a write
    m = P::mac_new();
    if (!P::is_zero(x.v)) P::mac_push(m, x.v, P::one());
    x -= a * b;
    P::mac_push(m, P::neg(a.v), b.v);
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
  bad += semantics<emu::Ieee<16, 8> >("bfloat16");
  bad += semantics<emu::Ieee<32, 8> >("binary32");
  bad += semantics<emu::Ieee<8, 4> >("e4m3");
  bad += semantics<emu::Ieee<8, 5> >("e5m2");
  bad += semantics<emu::Posit<8, 2> >("posit8.2");
  bad += semantics<emu::Posit<16, 2> >("posit16.2");
  bad += semantics<emu::Posit<32, 2> >("posit32.2");
  bad += semantics<emu::Ptf<8, 0x102> >("ptf8.2f");
  bad += semantics<emu::Ptf<16, 0x103> >("ptf16.3f");
  bad += semantics<emu::Ptf<32, 0x104> >("ptf32.4f");
  bad += semantics<emu::Ptf<8, 0x204> >("A8");
  bad += semantics<emu::Ptf<16, 0x202> >("A16");
  bad += semantics<emu::Ptf<32, 0x206> >("A32b");
  bad += semantics<emu::Takum<8> >("takum8");
  bad += semantics<emu::Takum<16> >("takum16");
  bad += semantics<emu::Takum<32> >("takum32");
  emu::set_format(1, 16, 2);
  bad += semantics<emu::Any>("any p16");
  emu::set_format(2, 16, 0x103);
  bad += semantics<emu::Any>("any ptf16");
  emu::set_format(4, 32, 0);
  bad += semantics<emu::Any>("any tk32");
  emu::set_format(0, 16, 5);
  bad += semantics<emu::Any>("any b16");
  printf("emu_smoke: %s\n", bad ? "FAIL" : "PASS");
  return bad != 0;
}
