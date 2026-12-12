// core_check: the compile-time policies (emu::Posit, emu::Takum, emu::Ptf: the formats'
// codecs on Float's header cores, core.h) against the round-1-verified raw path (posit_core_*,
// takum_core_*, ptfloat3_core_*: the operands packed into the core's IEEE format, the C
// model's ieee754_*_raw). Add, sub, mul, div: every pair when N is 0, else N random pairs;
// sqrt: every value up to 16 bits, else N/4; fma: N3 random triples (every triple at 8 bits
// when N3 is 0); MAC streams of 1 to 16 products: N3/8 streams, every partial value.
//   core_check FORMAT N N3 SEED [LO HI]   (N 0: the pairs with a first operand in [LO, HI) only,
//                                          and sqrt, fma and the MAC only when LO is 0)

#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "posit_emu.h"
#include "ptfloat3_emu.h"
#include "takum_emu.h"

static uint64_t rng = 88172645463325252ull;
static uint64_t rnd64() {
  rng ^= rng << 13;
  rng ^= rng >> 7;
  rng ^= rng << 17;
  return rng;
}

static long bad = 0, total = 0;
static void mismatch(const char *op, uint64_t a, uint64_t b, uint64_t c, uint64_t x, uint64_t y) {
  if (++bad <= 10)
    printf("MISMATCH %s %llx %llx %llx: new %llx old %llx\n", op, (unsigned long long)a, (unsigned long long)b,
           (unsigned long long)c, (unsigned long long)x, (unsigned long long)y);
}

// the raw path of each family, by the policy's parameters
template <class P> struct Old;
template <int DW, int ES, int RG> struct Old<emu::Posit<DW, ES, RG> > {
  typedef int64_t w;
  static w add(w a, w b) { return posit_core_add_(a, b, DW, ES); }
  static w sub(w a, w b) { return posit_core_sub_(a, b, DW, ES); }
  static w mul(w a, w b) { return posit_core_mul_(a, b, DW, ES); }
  static w div(w a, w b) { return posit_core_div_(a, b, DW, ES); }
  static w sqrt(w a) { return posit_core_sqrt_(a, DW, ES); }
  static w fma(w a, w b, w c) { return posit_core_fma_(a, b, c, DW, ES); }
  static ieee754_mac *mac_new() { return posit_core_mac_new_(DW, ES, RG); }
  static void mac_push(ieee754_mac *m, w a, w b) { posit_core_mac_push_(m, a, b, DW, ES); }
  static w mac_value(ieee754_mac *m) { return posit_core_mac_value_(m, DW, ES); }
  static w code(uint64_t x) { return (w)(x << (64 - DW)) >> (64 - DW); }
};
template <int DW, int RG> struct Old<emu::Takum<DW, RG> > {
  typedef uint64_t w;
  static w add(w a, w b) { return takum_core_add(a, b, DW); }
  static w sub(w a, w b) { return takum_core_sub(a, b, DW); }
  static w mul(w a, w b) { return takum_core_mul(a, b, DW); }
  static w div(w a, w b) { return takum_core_div(a, b, DW); }
  static w sqrt(w a) { return takum_core_sqrt(a, DW); }
  static w fma(w a, w b, w c) { return takum_core_fma(a, b, c, DW); }
  static ieee754_mac *mac_new() { return takum_core_mac_new(DW, RG); }
  static void mac_push(ieee754_mac *m, w a, w b) { takum_core_mac_push(m, a, b, DW); }
  static w mac_value(ieee754_mac *m) { return takum_core_mac_value(m, DW); }
  static w code(uint64_t x) { return DW == 64 ? x : x & ((1ull << DW) - 1); }
};
template <int DW, int M, int RG> struct Old<emu::Ptf<DW, M, RG> > {
  typedef int64_t w;
  static uint8_t o, u, z;
  static w add(w a, w b) { return ptfloat3_core_add_(a, b, 0, &o, &u, DW, M); }
  static w sub(w a, w b) { return ptfloat3_core_add_(a, b, 1, &o, &u, DW, M); }
  static w mul(w a, w b) { return ptfloat3_core_mul_(a, b, &o, &u, DW, M); }
  static w div(w a, w b) { return ptfloat3_core_div_(a, b, &o, &u, &z, DW, M); }
  static w sqrt(w a) { return ptfloat3_core_sqrt_(a, &o, &u, DW, M); }
  static w fma(w a, w b, w c) { return ptfloat3_core_fma_(a, b, c, &o, &u, DW, M); }
  static ieee754_mac *mac_new() { return ptfloat3_core_mac_new_(DW, M, RG); }
  static void mac_push(ieee754_mac *m, w a, w b) { ptfloat3_core_mac_push_(m, a, b, DW, M); }
  static w mac_value(ieee754_mac *m) { return ptfloat3_core_mac_value_(m, &o, &u, DW, M); }
  static w code(uint64_t x) { return (w)(x << (64 - DW)) >> (64 - DW); }
};
template <int DW, int M, int RG> uint8_t Old<emu::Ptf<DW, M, RG> >::o;
template <int DW, int M, int RG> uint8_t Old<emu::Ptf<DW, M, RG> >::u;
template <int DW, int M, int RG> uint8_t Old<emu::Ptf<DW, M, RG> >::z;

template <class P> struct Check {
  typedef Old<P> O;
  static const int DW = P::dw;
  static uint64_t dmask() { return DW == 64 ? ~0ull : (1ull << DW) - 1; }
  static typename P::word code(uint64_t x) { return (typename P::word)O::code(x & dmask()); }

  static void two(uint64_t x, uint64_t y) {
    typename P::word a = code(x), b = code(y);
#define ONE(op)                                    \
  {                                                \
    typename P::word n = P::op(a, b), o = O::op(a, b); \
    if (n != o) mismatch(#op, x, y, 0, n, o);      \
  }
    ONE(add) ONE(sub) ONE(mul) ONE(div)
#undef ONE
    total += 4;
  }
  static void sqrt1(uint64_t x) {
    typename P::word a = code(x), n = P::sqrt(a), o = O::sqrt(a);
    if (n != o) mismatch("sqrt", x, 0, 0, n, o);
    total++;
  }
  static void fma1(uint64_t x, uint64_t y, uint64_t z) {
    typename P::word n = P::fma(code(x), code(y), code(z)), o = O::fma(code(x), code(y), code(z));
    if (n != o) mismatch("fma", x, y, z, n, o);
    total++;
  }
  static void mac(long streams) {
    for (long i = 0; i < streams; i++) {
      typename P::mac_t *mn = P::mac_new();
      ieee754_mac *mo = O::mac_new();
      int len = 1 + (int)(rnd64() % 16);
      for (int k = 0; k < len; k++) {
        typename P::word a = code(rnd64()), b = code(rnd64());
        P::mac_push(mn, a, b);
        O::mac_push(mo, a, b);
        typename P::word n = P::mac_value(mn), o = O::mac_value(mo);
        if (n != o) mismatch("mac", a, b, k, n, o);
        total++;
      }
      P::mac_free(mn);
      ieee754_mac_free(mo);
    }
  }
  static void run(const char *name, long n, long n3, uint64_t lo, uint64_t hi) {
    if (!n) {
      if (hi > dmask() + 1) hi = dmask() + 1;
      for (uint64_t x = lo; x < hi; x++)
        for (uint64_t y = 0; y <= dmask(); y++) two(x, y);
      if (lo) {
        printf("%s [%llu, %llu): %ld results, %ld mismatches\n", name, (unsigned long long)lo, (unsigned long long)hi,
               total, bad);
        return;
      }
    }
    else
      for (long i = 0; i < n; i++) two(rnd64(), rnd64());
    if (DW <= 16)
      for (uint64_t x = 0; x <= dmask(); x++) sqrt1(x);
    else
      for (long i = 0; i < n / 4; i++) sqrt1(rnd64());
    if (!n3 && DW <= 8)
      for (uint64_t x = 0; x <= dmask(); x++)
        for (uint64_t y = 0; y <= dmask(); y++)
          for (uint64_t z = 0; z <= dmask(); z++) fma1(x, y, z);
    else
      for (long i = 0; i < n3; i++) fma1(rnd64(), rnd64(), rnd64());
    mac(n3 ? n3 / 8 : 100000);
    if (!n)
      printf("%s [%llu, %llu) and sqrt, fma, mac: %ld results, %ld mismatches\n", name, (unsigned long long)lo,
             (unsigned long long)hi, total, bad);
    else
      printf("%s: %ld results, %ld mismatches\n", name, total, bad);
  }
};

int main(int argc, char **argv) {
  if (argc < 5) return 2;
  const char *f = argv[1];
  long n = atol(argv[2]), n3 = atol(argv[3]);
  rng += strtoull(argv[4], 0, 0) * 0x9e3779b97f4a7c15ull;
  uint64_t lo = argc > 5 ? strtoull(argv[5], 0, 0) : 0, hi = argc > 6 ? strtoull(argv[6], 0, 0) : ~0ull;
  bool found = false;
#define F(name, P)              \
  if (!strcmp(f, name)) {       \
    Check<P>::run(name, n, n3, lo, hi); \
    found = true;               \
  }
  using namespace emu;
  typedef Posit<8, 0> p8_0;
  typedef Posit<8, 2> p8_2;
  typedef Posit<16, 1> p16_1;
  typedef Posit<16, 2> p16_2;
  typedef Posit<32, 2> p32_2;
  typedef Posit<64, 2> p64_2;
  typedef Takum<8> t8;
  typedef Takum<16> t16;
  typedef Takum<32> t32;
  typedef Ptf<8, 0x102> f8_2f;
  typedef Ptf<16, 0x103> f16_3f;
  typedef Ptf<32, 0x104> f32_4f;
  typedef Ptf<8, 0x204> f8_a8;
  typedef Ptf<16, 0x202> f16_a16;
  typedef Ptf<32, 0x206> f32_a32b;
  typedef Ptf<16, 2> f16_r2;
  typedef Ptf<32, 3> f32_r3;
  typedef Ptf<8, 0x201> f8_t1;
  typedef Ptf<8, 0x203> f8_t3;
  typedef Ptf<16, 0x201> f16_t1;
  F("posit8.0", p8_0) F("posit8", p8_2) F("posit16.1", p16_1) F("posit16", p16_2) F("posit32", p32_2)
  F("posit64", p64_2) F("takum8", t8) F("takum16", t16) F("takum32", t32) F("ptf8.2f", f8_2f)
  F("ptf16.3f", f16_3f) F("ptf32.4f", f32_4f) F("ptf8.a8", f8_a8) F("ptf16.a16", f16_a16)
  F("ptf32.a32b", f32_a32b) F("ptf16.r2", f16_r2) F("ptf32.r3", f32_r3) F("ptf8.t1", f8_t1) F("ptf8.t3", f8_t3)
  F("ptf16.t1", f16_t1)
  return found ? bad != 0 : 2;
}
