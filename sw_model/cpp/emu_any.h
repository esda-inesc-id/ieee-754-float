// emu::Any: a format policy of emu::Num (emu.h) chosen at run time, one format per program:
// emu::set_format(kind, dw, p), or the environment FMT_KIND, FMT_DW, FMT_EW (as the study's
// fmt.hpp) at the first use. kind: 0 IEEE (p: exponent width), 1 posit (p: es), 2 PT-Float
// (p: the C model's m), 4 linear takum (p unused). FMT_RG (default 8): the MAC's right guard
// bits.
//
// Needs the families' headers on the include path: posit_core.h (posit repo, software/pc),
// ptfloat3_core.h (pt-float-3, software/pc), takum_core.h and takumlib.h (takum repo,
// software), and their libraries linked; -DEMU_NO_POSIT, -DEMU_NO_PTF or -DEMU_NO_TAKUM leave
// a family out.
//
//   #include "emu_any.h"
//   typedef emu::Num<emu::Any> F;

#ifndef EMU_ANY_H
#define EMU_ANY_H

#include <cstdio>

#include "emu.h"
#ifndef EMU_NO_POSIT
#include "posit_core.h"
#endif
#ifndef EMU_NO_PTF
#include "ptfloat3_core.h"
#endif
#ifndef EMU_NO_TAKUM
#include "takum_core.h"
#include "takumlib.h"
#endif

namespace emu {

enum { KIND_IEEE = 0, KIND_POSIT = 1, KIND_PTF = 2, KIND_TAKUM = 4 };

struct AnyFormat {
  int kind, dw, p, rg, special;
  bool set;
  long id;  // changes with the format
};
inline AnyFormat &any_format() {
  static AnyFormat f = {0, 0, 0, 0, 0, false, 0};
  return f;
}
inline void set_format(int kind, int dw, int p, int rg = 8) {
  AnyFormat &f = any_format();
  f.id++;
  f.kind = kind;
  f.dw = dw;
  f.p = p;
  f.rg = rg;
  f.special = ieee754_special_of(dw, p);
  f.set = true;
}
inline const AnyFormat &fmt() {
  AnyFormat &f = any_format();
  if (!f.set) {
    const char *a = getenv("FMT_KIND"), *b = getenv("FMT_DW"), *c = getenv("FMT_EW"), *r = getenv("FMT_RG");
    if (!a || !b || !c) {
      std::fprintf(stderr, "emu::Any: set FMT_KIND, FMT_DW, FMT_EW, or call emu::set_format\n");
      std::exit(2);
    }
    set_format(atoi(a), atoi(b), (int)strtol(c, 0, 0), r ? atoi(r) : 8);
  }
  return f;
}

struct Any : CMac {
  typedef int64_t word;  // IEEE and takums: the code in the low dw bits; posits, PT-Floats: sign-extended
  struct Kind {
    bool on;
    Kind() : on(fmt().kind == KIND_IEEE && fmt().special != IEEE754_SPECIAL_IEEE) {
      if (on) ieee754_set_special(fmt().special);
    }
    ~Kind() {
      if (on) ieee754_set_special(IEEE754_SPECIAL_IEEE);
    }
  };
  static uint8_t &flag() {
    static uint8_t f;
    return f;
  }
  static int64_t sx(word a) { return (int64_t)((uint64_t)a << (64 - fmt().dw)) >> (64 - fmt().dw); }
  static word mask(uint64_t a) { return fmt().dw == 64 ? (word)a : (word)(a & ((1ull << fmt().dw) - 1)); }
  static void bad() {
    std::fprintf(stderr, "emu::Any: format kind %d not built in\n", fmt().kind);
    std::exit(2);
  }
  // pack of a raw result (flags f, *s, *e, *m: read after the call that sets them)
  static word ieee_raw(unsigned f, const int *s, const uint64_t *e, const ieee754_u128 *m) {
    return (word)(ieee754_pack_raw)(f, *s, *e, *m, fmt().dw, fmt().p);
  }

#define EMU_ANY_DISPATCH(ieee, posit, ptf, takum) \
  const AnyFormat &F = fmt();                     \
  (void)F;                                        \
  switch (F.kind) {                               \
    case KIND_IEEE: {                             \
      Kind k_;                                    \
      ieee;                                       \
    }                                             \
    EMU_ANY_POSIT(posit)                          \
    EMU_ANY_PTF(ptf)                              \
    EMU_ANY_TAKUM(takum)                          \
    default: bad();                               \
  }                                               \
  return 0;

#ifndef EMU_NO_POSIT
#define EMU_ANY_POSIT(x) \
  case KIND_POSIT: {     \
    x;                   \
  }
#else
#define EMU_ANY_POSIT(x)
#endif
#ifndef EMU_NO_PTF
#define EMU_ANY_PTF(x) \
  case KIND_PTF: {     \
    x;                 \
  }
#else
#define EMU_ANY_PTF(x)
#endif
#ifndef EMU_NO_TAKUM
#define EMU_ANY_TAKUM(x) \
  case KIND_TAKUM: {     \
    x;                   \
  }
#else
#define EMU_ANY_TAKUM(x)
#endif

  static word from_double(double d) {
    EMU_ANY_DISPATCH(return (word)(ieee754_from_double)(d, F.dw, F.p), return posit_core_from_double_(d, F.dw, F.p),
                     return ptfloat3_core_from_double_(d, F.dw, F.p), return (word)takum_from_double(d, F.dw))
  }
  static double to_double(word a) {
    EMU_ANY_DISPATCH(return (ieee754_to_double)((uint64_t)a, F.dw, F.p), return posit_core_to_double_(a, F.dw, F.p),
                     return ptfloat3_core_to_double_(a, F.dw, F.p), return takum_to_double((uint64_t)a, F.dw))
  }
  static word add(word a, word b) {
    EMU_ANY_DISPATCH(return (word)(ieee754_add)((uint64_t)a, (uint64_t)b, F.dw, F.p),
                     return posit_core_add_(a, b, F.dw, F.p),
                     return ptfloat3_core_add_(a, b, 0, &flag(), &flag(), F.dw, F.p),
                     return (word)takum_core_add((uint64_t)a, (uint64_t)b, F.dw))
  }
  static word sub(word a, word b) {
    EMU_ANY_DISPATCH(return (word)(ieee754_sub)((uint64_t)a, (uint64_t)b, F.dw, F.p),
                     return posit_core_sub_(a, b, F.dw, F.p),
                     return ptfloat3_core_add_(a, b, 1, &flag(), &flag(), F.dw, F.p),
                     return (word)takum_core_sub((uint64_t)a, (uint64_t)b, F.dw))
  }
  static word mul(word a, word b) {
    EMU_ANY_DISPATCH(return (word)(ieee754_mul)((uint64_t)a, (uint64_t)b, F.dw, F.p),
                     return posit_core_mul_(a, b, F.dw, F.p),
                     return ptfloat3_core_mul_(a, b, &flag(), &flag(), F.dw, F.p),
                     return (word)takum_core_mul((uint64_t)a, (uint64_t)b, F.dw))
  }
  static word div(word a, word b) {
    EMU_ANY_DISPATCH(return (word)(ieee754_div)((uint64_t)a, (uint64_t)b, F.dw, F.p),
                     return posit_core_div_(a, b, F.dw, F.p),
                     return ptfloat3_core_div_(a, b, &flag(), &flag(), &flag(), F.dw, F.p),
                     return (word)takum_core_div((uint64_t)a, (uint64_t)b, F.dw))
  }
  static word sqrt(word a) {
    int s;
    uint64_t e;
    ieee754_u128 m;
    EMU_ANY_DISPATCH(return ieee_raw((ieee754_sqrt_raw)((uint64_t)a, F.dw, F.p, &s, &e, &m), &s, &e, &m),
                     return posit_core_sqrt_(a, F.dw, F.p), return ptfloat3_core_sqrt_(a, &flag(), &flag(), F.dw, F.p),
                     return (word)takum_core_sqrt((uint64_t)a, F.dw))
  }
  static word fma(word a, word b, word c) {
    EMU_ANY_DISPATCH(return (word)(ieee754_fma)((uint64_t)a, (uint64_t)b, (uint64_t)c, F.dw, F.p),
                     return posit_core_fma_(a, b, c, F.dw, F.p),
                     return ptfloat3_core_fma_(a, b, c, &flag(), &flag(), F.dw, F.p),
                     return (word)takum_core_fma((uint64_t)a, (uint64_t)b, (uint64_t)c, F.dw))
  }
  static bool ieee() { return fmt().kind == KIND_IEEE; }
  static word neg(word a) {
    if (ieee()) return a ^ ((word)1 << (fmt().dw - 1));
    if (fmt().kind == KIND_TAKUM) return mask(0 - (uint64_t)a);
    return sx(-a);
  }
  static bool neg_sign(word a) { return (a >> (fmt().dw - 1)) & 1; }
  static bool is_zero(word a) { return ieee() ? !(a & (word)((~0ull) >> (65 - fmt().dw))) : !a; }
  static bool lt(word a, word b) { return ieee() ? to_double(a) < to_double(b) : sx(a) < sx(b); }
  static bool le(word a, word b) { return ieee() ? to_double(a) <= to_double(b) : sx(a) <= sx(b); }
  static bool eq(word a, word b) { return ieee() ? to_double(a) == to_double(b) : a == b; }
  static word one() {
    if (ieee()) return (word)(((1ull << (fmt().p - 1)) - 1) << (fmt().dw - fmt().p - 1));
    return (word)1 << (fmt().dw - 2);
  }
  static long format_id() { return fmt().id; }
  static ieee754_mac *mac_new() {
    ieee754_mac *r = 0;
    const AnyFormat &F = fmt();
    switch (F.kind) {
      case KIND_IEEE: {
        Kind k;
        r = (ieee754_mac_new)(F.dw, F.p, 0, F.rg);
        ieee754_mac_set_fast(r, 1);
        break;
      }
#ifndef EMU_NO_POSIT
      case KIND_POSIT: r = posit_core_mac_new_(F.dw, F.p, F.rg); break;
#endif
#ifndef EMU_NO_PTF
      case KIND_PTF: r = ptfloat3_core_mac_new_(F.dw, F.p, F.rg); break;
#endif
#ifndef EMU_NO_TAKUM
      case KIND_TAKUM: r = takum_core_mac_new(F.dw, F.rg); break;
#endif
      default: bad();
    }
    return r;
  }
  static void mac_push(ieee754_mac *mac, word a, word b) {
    const AnyFormat &F = fmt();
    switch (F.kind) {
      case KIND_IEEE: (ieee754_mac_push)(mac, (uint64_t)a, (uint64_t)b); break;
#ifndef EMU_NO_POSIT
      case KIND_POSIT: posit_core_mac_push_(mac, a, b, F.dw, F.p); break;
#endif
#ifndef EMU_NO_PTF
      case KIND_PTF: ptfloat3_core_mac_push_(mac, a, b, F.dw, F.p); break;
#endif
#ifndef EMU_NO_TAKUM
      case KIND_TAKUM: takum_core_mac_push(mac, (uint64_t)a, (uint64_t)b, F.dw); break;
#endif
      default: bad();
    }
  }
  static word mac_value(const ieee754_mac *mac) {
    int s;
    uint64_t e;
    ieee754_u128 m;
    EMU_ANY_DISPATCH(return ieee_raw((ieee754_mac_peek_raw)(mac, &s, &e, &m), &s, &e, &m),
                     return posit_core_mac_value_(mac, F.dw, F.p),
                     return ptfloat3_core_mac_value_(mac, &flag(), &flag(), F.dw, F.p),
                     return (word)takum_core_mac_value(mac, F.dw))
  }
#undef EMU_ANY_DISPATCH
#undef EMU_ANY_POSIT
#undef EMU_ANY_PTF
#undef EMU_ANY_TAKUM
};

}  // namespace emu

#endif
