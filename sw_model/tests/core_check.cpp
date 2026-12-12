// core_check: emu::core (cpp/core.h) against the C model's raw operations (ieee754_*_raw,
// ieee754_pack_raw), on IEEE encodings: raw results (the flags; with flags 0, sign, exponent
// and significand) and packed results. Two-operand ops exhaustive when n2 is 0 (8 and 16-bit
// formats), else n2 random pairs; sqrt exhaustive up to 32 bits; fma n3 random triples.
//   core_check FORMAT N2 N3 SEED     FORMAT: b16 bf16 e4m3 e5m2 e3m4 b32 tf32-like (see main)

#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "core.h"

using namespace emu::core;

static uint64_t rng = 88172645463325252ull;
static uint64_t rnd64() {
  rng ^= rng << 13;
  rng ^= rng >> 7;
  rng ^= rng << 17;
  return rng;
}

static long bad = 0, total = 0;

template <int DW, int EW, int KIND> struct Check {
  typedef IeeeCodec<DW, EW, KIND> Codec;
  typedef typename Codec::C C;
  static uint64_t dmask() { return DW == 64 ? ~0ull : (1ull << DW) - 1; }

  static bool same(const Raw &r, unsigned f, int s, uint64_t e, ieee754_u128 m) {
    if (r.flags != f) return false;
    if (f) return true;
    return r.sign == s && r.exp == e && (ieee754_u128)r.man == m;
  }
  static void report(const char *op, uint64_t a, uint64_t b, uint64_t c, const Raw &r, unsigned f, int s, uint64_t e,
                     ieee754_u128 m) {
    if (++bad <= 10)
      printf("MISMATCH %s %llx %llx %llx: core f%u s%d e%llx m%llx, model f%u s%d e%llx m%llx\n", op,
             (unsigned long long)a, (unsigned long long)b, (unsigned long long)c, r.flags, r.sign,
             (unsigned long long)r.exp, (unsigned long long)r.man, f, s, (unsigned long long)e, (unsigned long long)m);
  }
  static void pack_check(const char *op, uint64_t a, uint64_t b, const Raw &r) {
    uint64_t p = Codec::pack(r, ieee754_get_rounding());
    uint64_t q = (uint64_t)ieee754_pack_raw(r.flags, r.sign, r.exp, r.man, DW, EW) & dmask();
    if (p != q && ++bad <= 10)
      printf("PACK MISMATCH %s %llx %llx: core %llx model %llx\n", op, (unsigned long long)a, (unsigned long long)b,
             (unsigned long long)p, (unsigned long long)q);
  }

  static void two(uint64_t a, uint64_t b) {
    Op ua = Codec::unpack(a), ub = Codec::unpack(b);
    int s;
    uint64_t e;
    ieee754_u128 m;
    unsigned f;
    Raw r;
#define ONE(name, expr)                                                   \
  r = expr;                                                               \
  f = ieee754_##name##_raw(a, b, DW, EW, &s, &e, &m);                     \
  if (!same(r, f, s, e, m)) report(#name, a, b, 0, r, f, s, e, m);        \
  pack_check(#name, a, b, r);
    ONE(add, C::add(ua, ub));
    ONE(sub, C::sub(ua, ub));
    ONE(mul, C::mul(ua, ub));
    ONE(div, C::div(ua, ub));
#undef ONE
    total += 4;
  }
  static void sqrt1(uint64_t a) {
    Op ua = Codec::unpack(a);
    int s;
    uint64_t e;
    ieee754_u128 m;
    Raw r = C::sqrt(ua);
    unsigned f = ieee754_sqrt_raw(a, DW, EW, &s, &e, &m);
    if (!same(r, f, s, e, m)) report("sqrt", a, 0, 0, r, f, s, e, m);
    pack_check("sqrt", a, 0, r);
    total++;
  }
  static void fma1(uint64_t a, uint64_t b, uint64_t c) {
    int s;
    uint64_t e;
    ieee754_u128 m;
    Raw r = C::fma(Codec::unpack(a), Codec::unpack(b), Codec::unpack(c));
    unsigned f = ieee754_fma_raw(a, b, c, DW, EW, &s, &e, &m);
    if (!same(r, f, s, e, m)) report("fma", a, b, c, r, f, s, e, m);
    pack_check("fma", a, b, r);
    total++;
  }
  // streams of 1 to 16 products: core::Mac and ieee754_mac_push_unpacked (the C model's fast
  // MAC with unpacked operands) against the C model's fast MAC (ieee754_mac_push_w)
  template <bool SUBN, bool LOOP1, int RG> static void mac1(ieee754_mac *x, ieee754_mac *y, long n) {
    for (long i = 0; i < n; i++) {
      Mac<DW - EW, EW, RG, LOOP1, SUBN> h;
      ieee754_mac_clear(x);
      ieee754_mac_clear(y);
      int len = 1 + (int)(rnd64() % 16);
      for (int k = 0; k < len; k++) {
        uint64_t a = rnd64() & dmask(), b = rnd64() & dmask();
        Op ua = Codec::unpack(a), ub = Codec::unpack(b);
        h.push(ua, ub);
        ieee754_unpacked ca = C::c_op(ua), cb = C::c_op(ub);
        ieee754_mac_push_unpacked(x, &ca, &cb);
        ieee754_mac_push_w(y, a, b);
        int s;
        uint64_t e;
        ieee754_u128 m;
        unsigned f = ieee754_mac_peek_raw(y, &s, &e, &m);
        Raw r = h.value();
        if (!same(r, f, s, e, m)) report("mac", a, b, k, r, f, s, e, m);
        r.flags = ieee754_mac_peek_raw(x, &r.sign, &r.exp, &m);
        r.man = (uint64_t)m;
        if (!same(r, f, s, e, m)) report("mac_unpacked", a, b, k, r, f, s, e, m);
        total += 2;
      }
    }
  }
  template <bool SUBN> static void mac(long n) {
    for (int loop1 = 0; loop1 < 2; loop1++)
      for (int rg = 0; rg <= 8; rg += 8) {
        ieee754_mac *x = ieee754_mac_new(DW, EW, 0, rg), *y = ieee754_mac_new(DW, EW, 0, rg);
        ieee754_mac_set_loop1(x, loop1);
        ieee754_mac_set_loop1(y, loop1);
        ieee754_mac_set_fast(x, 1);
        ieee754_mac_set_fast(y, 1);
        if (loop1 && rg) mac1<SUBN, true, 8>(x, y, n);
        if (loop1 && !rg) mac1<SUBN, true, 0>(x, y, n);
        if (!loop1 && rg) mac1<SUBN, false, 8>(x, y, n);
        if (!loop1 && !rg) mac1<SUBN, false, 0>(x, y, n);
        ieee754_mac_free(x);
        ieee754_mac_free(y);
      }
  }

  static void run(const char *name, long n2, long n3) {
    ieee754_set_special(KIND);
    for (int sub = 1; sub >= 0; sub--) {
      ieee754_set_subnormals(sub);
      for (int rm = 0; rm < 5; rm++) {
        ieee754_set_rounding(rm);
        // exhaustive pairs once (the operations do not depend on the modes, only pack does)
        if (!n2 && (DW <= 8 || (sub && !rm)))
          for (uint64_t a = 0; a <= dmask(); a++)
            for (uint64_t b = 0; b <= dmask(); b++) two(a, b);
        else
          for (long i = 0; i < (n2 ? n2 : 1000000); i++) two(rnd64() & dmask(), rnd64() & dmask());
        if (DW <= 16)
          for (uint64_t a = 0; a <= dmask(); a++) sqrt1(a);
        else
          for (long i = 0; i < n2 / 4; i++) sqrt1(rnd64() & dmask());
        for (long i = 0; i < n3; i++) fma1(rnd64() & dmask(), rnd64() & dmask(), rnd64() & dmask());
        if (sub)
          mac<true>(n3 / 64);
        else
          mac<false>(n3 / 64);
      }
    }
    printf("%s: %ld results, %ld mismatches\n", name, total, bad);
  }
};

int main(int argc, char **argv) {
  if (argc < 5) return 2;
  const char *fmt = argv[1];
  long n2 = atol(argv[2]), n3 = atol(argv[3]);
  rng += strtoull(argv[4], 0, 0) * 0x9e3779b97f4a7c15ull;
#define F(name, dw, ew, kind) \
  if (!strcmp(fmt, name)) Check<dw, ew, kind>::run(name, n2, n3);
  F("e4m3", 8, 4, IEEE754_SPECIAL_FN)
  F("e5m2", 8, 5, IEEE754_SPECIAL_IEEE)
  F("e3m4", 8, 3, IEEE754_SPECIAL_IEEE)
  F("e2m5", 8, 2, IEEE754_SPECIAL_FINITE)
  F("b16", 16, 5, IEEE754_SPECIAL_IEEE)
  F("bf16", 16, 8, IEEE754_SPECIAL_IEEE)
  F("b32", 32, 8, IEEE754_SPECIAL_IEEE)
  F("e10m21", 32, 10, IEEE754_SPECIAL_IEEE)
  F("b64", 64, 11, IEEE754_SPECIAL_IEEE)
  return bad != 0;
}
