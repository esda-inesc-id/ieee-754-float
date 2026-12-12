// ns per add, mul and div (1M each, operands log-uniform in 2^+-8 as the 2026-12-11
// microbenchmark): the previous libraries' ops, and emu::Num (compile-time format: the
// families' codecs on Float's header cores, core.h; and emu::Any at run time, on the C model's
// raw cores).
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#include "emu_any.h"
#include "posit_emu.h"
#include "ptfloat3_emu.h"
#include "takum_emu.h"
extern "C" {
uint64_t old_ieee754_add(uint64_t, uint64_t, int, int);
uint64_t old_ieee754_mul(uint64_t, uint64_t, int, int);
uint64_t old_ieee754_div(uint64_t, uint64_t, int, int);
#include "positlib.h"
}
#include "takumlib.h"
// the PT-Float library's own ops (iob_ptfloat3.c, C linkage)
extern "C" {
typedef struct {
  uint8_t sign;
  int64_t exp;
  unsigned __int128 sig;
} ptfU;
ptfU ptfloat3_unpack_(int64_t, int32_t, int32_t);
ptfU ptfloat3_add_sub(ptfU, ptfU, uint8_t *, uint8_t, int32_t, int32_t);
ptfU ptfloat3_mul_(ptfU, int32_t, ptfU, int32_t, uint8_t *, uint8_t *, int32_t, int32_t);
ptfU ptfloat3_div_(ptfU, int32_t, ptfU, int32_t, uint8_t *, uint8_t *, uint8_t *, int32_t, int32_t);
int64_t ptfloat3_pack_(ptfU, uint8_t *, uint8_t *, int32_t, int32_t);
}

#define N 1000000
static double now() {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return t.tv_sec * 1e9 + t.tv_nsec;
}
static double X[N], Y[N];
static int64_t A[N], B[N];
static volatile int64_t sink;

#define TIME(res, expr)                               \
  do {                                                \
    double t0_ = now();                               \
    int64_t s_ = 0;                                   \
    for (int i = 0; i < N; i++) s_ ^= (int64_t)(expr); \
    res = (now() - t0_) / N;                          \
    sink = s_;                                        \
  } while (0)

// ns per x += a*b (the MAC stream: push, peek, pack) and per fused c + a*b
template <class P> void mac_time(const char *name) {
  typedef emu::Num<P> F;
  static F *a = new F[N], *b = new F[N];
  for (int i = 0; i < N; i++) {
    a[i] = X[i];
    b[i] = Y[i];
  }
  double tmac, tfma, tdot, tadd;
  F s = 0.0, r;
  TIME(tadd, (r = a[i] + b[i]).v);
  TIME(tmac, (s += a[i] * b[i]).v);
  TIME(tfma, (r = a[i] * b[i] + a[i]).v);
  TIME(tdot, (r = a[i] * b[i] + b[i] * a[(i + 1) % N]).v);
  printf("%-10s %8.1f %8.1f %8.1f %8.1f\n", name, tadd, tmac, tfma, tdot);
}

template <class P> void num_time(double *ta, double *tm, double *td = 0) {
  typedef emu::Num<P> F;
  static F *a = new F[N], *b = new F[N];
  for (int i = 0; i < N; i++) {
    a[i] = X[i];
    b[i] = Y[i];
  }
  F r;
  TIME(*ta, (r = a[i] + b[i]).v);
  TIME(*tm, (r = a[i] * b[i]).v);
  if (td) TIME(*td, (r = a[i] / b[i]).v);
}

static void row(const char *name, double oa, double om, double od, double ca, double cm, double cd, double ra, double rm) {
  printf("%-10s %8.1f %8.1f %8.1f %8.1f %8.1f %8.1f %8.1f %8.1f\n", name, oa, om, od, ca, cm, cd, ra, rm);
}

int main() {
  srand(7);
  for (int i = 0; i < N; i++) {
    X[i] = ldexp(1 + rand() / (double)RAND_MAX, rand() % 17 - 8);
    Y[i] = ldexp(1 + rand() / (double)RAND_MAX, rand() % 17 - 8);
  }
  printf("ns/op, 1M ops each: old = the previous library op (IEEE: Float's model before emu, 29f9aa5);\n"
         "Num = emu::Num<policy> (compile-time format, header cores); Any = emu::Num<emu::Any> (run-time format)\n");
  printf("%-10s %8s %8s %8s %8s %8s %8s %8s %8s\n", "format", "old_add", "old_mul", "old_div", "Num_add", "Num_mul",
         "Num_div", "Any_add", "Any_mul");
  double oa, om, od, ca, cm, cd, ra, rm;
  uint8_t o, u, z;
  // IEEE
  {
    int f[3][2] = {{16, 5}, {16, 8}, {32, 8}};
    const char *nm_[3] = {"binary16", "bfloat16", "binary32"};
    for (int k = 0; k < 3; k++) {
      int dw = f[k][0], ew = f[k][1];
      for (int i = 0; i < N; i++) A[i] = (ieee754_from_double)(X[i], dw, ew), B[i] = (ieee754_from_double)(Y[i], dw, ew);
      TIME(oa, old_ieee754_add(A[i], B[i], dw, ew));
      TIME(om, old_ieee754_mul(A[i], B[i], dw, ew));
      TIME(od, old_ieee754_div(A[i], B[i], dw, ew));
      if (k == 0) num_time<emu::Ieee<16, 5> >(&ca, &cm, &cd);
      if (k == 1) num_time<emu::Ieee<16, 8> >(&ca, &cm, &cd);
      if (k == 2) num_time<emu::Ieee<32, 8> >(&ca, &cm, &cd);
      emu::set_format(0, dw, ew);
      num_time<emu::Any>(&ra, &rm);
      row(nm_[k], oa, om, od, ca, cm, cd, ra, rm);
    }
  }
  // PT-Float
  {
    int f[4][2] = {{16, 0x103}, {16, 0x202}, {32, 0x104}, {32, 0x206}};
    const char *nm_[4] = {"ptf16.3f", "A16", "ptf32.4f", "A32b"};
    for (int k = 0; k < 4; k++) {
      int dw = f[k][0], m = f[k][1];
      for (int i = 0; i < N; i++) A[i] = ptfloat3_core_from_double_(X[i], dw, m), B[i] = ptfloat3_core_from_double_(Y[i], dw, m);
      TIME(oa, ptfloat3_pack_(ptfloat3_add_sub(ptfloat3_unpack_(A[i], dw, m), ptfloat3_unpack_(B[i], dw, m), &o, 0, dw, m), &o, &u, dw, m));
      TIME(om, ptfloat3_pack_(ptfloat3_mul_(ptfloat3_unpack_(A[i], dw, m), 0, ptfloat3_unpack_(B[i], dw, m), 0, &o, &u, dw, m), &o, &u, dw, m));
      TIME(od, ptfloat3_pack_(ptfloat3_div_(ptfloat3_unpack_(A[i], dw, m), 0, ptfloat3_unpack_(B[i], dw, m), 0, &o, &u, &z, dw, m), &o, &u, dw, m));
      if (k == 0) num_time<emu::Ptf<16, 0x103> >(&ca, &cm, &cd);
      if (k == 1) num_time<emu::Ptf<16, 0x202> >(&ca, &cm, &cd);
      if (k == 2) num_time<emu::Ptf<32, 0x104> >(&ca, &cm, &cd);
      if (k == 3) num_time<emu::Ptf<32, 0x206> >(&ca, &cm, &cd);
      emu::set_format(2, dw, m);
      num_time<emu::Any>(&ra, &rm);
      row(nm_[k], oa, om, od, ca, cm, cd, ra, rm);
    }
  }
  // posits and takums
  for (int dw = 16; dw <= 32; dw += 16) {
    for (int i = 0; i < N; i++) A[i] = double2posit_(X[i], dw, 2), B[i] = double2posit_(Y[i], dw, 2);
    TIME(oa, posit_add_(A[i], B[i], dw, 2));
    TIME(om, posit_mul_(A[i], B[i], dw, 2));
    TIME(od, posit_div_(A[i], B[i], dw, 2));
    if (dw == 16) num_time<emu::Posit<16, 2> >(&ca, &cm, &cd);
    else num_time<emu::Posit<32, 2> >(&ca, &cm, &cd);
    emu::set_format(1, dw, 2);
    num_time<emu::Any>(&ra, &rm);
    row(dw == 16 ? "posit16.2" : "posit32.2", oa, om, od, ca, cm, cd, ra, rm);
  }
  for (int dw = 16; dw <= 32; dw += 16) {
    for (int i = 0; i < N; i++) A[i] = takum_from_double(X[i], dw), B[i] = takum_from_double(Y[i], dw);
    TIME(oa, takum_add(A[i], B[i], dw));
    TIME(om, takum_mul(A[i], B[i], dw));
    TIME(od, takum_div(A[i], B[i], dw));
    if (dw == 16) num_time<emu::Takum<16> >(&ca, &cm, &cd);
    else num_time<emu::Takum<32> >(&ca, &cm, &cd);
    emu::set_format(4, dw, 0);
    num_time<emu::Any>(&ra, &rm);
    row(dw == 16 ? "takum16" : "takum32", oa, om, od, ca, cm, cd, ra, rm);
  }
  printf("\nns per op of emu::Num: a + b, x += a*b (MAC stream), c + a*b (ffma), a*b + c*d (one MAC stream)\n");
  printf("format          a+b  x+=a*b  c+a*b  a*b+c*d\n");
  mac_time<emu::Ieee<16, 5> >("binary16");
  mac_time<emu::Ieee<32, 8> >("binary32");
  mac_time<emu::Ptf<16, 0x103> >("ptf16.3f");
  mac_time<emu::Ptf<32, 0x206> >("A32b");
  mac_time<emu::Posit<16, 2> >("posit16.2");
  mac_time<emu::Posit<32, 2> >("posit32.2");
  mac_time<emu::Takum<16> >("takum16");
  mac_time<emu::Takum<32> >("takum32");
  return 0;
}
