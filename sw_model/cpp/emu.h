// emu::Num<P>: a number type that runs published C++ codes in another format, structured as
// the hardware: each format family unpacks its operands into one of Float's cores, the core
// computes the result before rounding, and the family's pack rounds it once.
//
// The format policy P (a family and its parameters, fixed at compile time) gives the
// operations on codes; this header has the IEEE policies (Float's own units), the others
// come with their families:
//   emu::Ieee<DW, EW>             IEEE 754 (Float), e.g. emu::Ieee<16, 5>, emu::Ieee<8, 4> (E4M3,
//                                 OCP special values), emu::Ieee<16, 8> (bfloat16)
//   emu::Posit<DW, ES>            posits (posit repo, software/pc/posit_emu.h)
//   emu::Ptf<DW, M>               PT-Float (pt-float-3, software/pc/ptfloat3_emu.h); M as the C
//                                 model's m: 0x100 | ES_W (fixed ES), 0x200 | id (code tables)
//   emu::Takum<DW>                linear takums (takum repo, software/takum_emu.h)
//   emu::Any                      any of them, chosen at run time (sw_model/cpp/emu_any.h)
//
// Semantics (as the hardware's units):
//   - every +, -, *, /, sqrt and conversion rounds once to the format;
//   - a*b is a pending product (emu::Prod), exact: used as a value by itself it is rounded
//     (Num t = a*b; f(a*b); a*b < c); c + a*b, a*b + c, a*b - c and c - a*b are one fused
//     multiply-add (Float's ffma core), rounded once; a*b + c*d fuses a*b with c*d rounded;
//   - x += a*b and x += y accumulate in x's own MAC stream (Float's fmac core as the format's
//     MAC unit: a product exactly, any other value as value*1), which persists across +=
//     while x keeps the value the stream gave it; x's value is the stream's sum rounded once;
//     any other write to x (=, -=, *=, /=, ++, a constructor) ends the stream;
//   - fma(a, b, c) is a*b + c rounded once;
//   - other library functions (sin, exp, pow, ...) are computed in double and rounded once.
// A product kept in a variable is rounded there (Num t = a*b; x = t + c is a rounded product
// plus c); auto t = a*b would keep it pending (an emu::Prod), so declare the type.

#ifndef EMU_H
#define EMU_H

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <type_traits>
#include <unordered_map>

#include "ieee754_model.h"

namespace emu {

//
// The MAC streams of +=, kept outside the numbers (which stay plain memory, 8 bytes) by
// address; a stream is valid while its number holds the value the stream gave it (a number
// written without the class, by memset or memcpy, starts a new stream)
//
struct Stream {
  ieee754_mac *mac;
  int64_t val;
};
inline std::unordered_map<const void *, Stream> &streams() {
  // never destroyed: numbers of static storage may end after it
  static std::unordered_map<const void *, Stream> *s = new std::unordered_map<const void *, Stream>;
  return *s;
}
inline size_t &stream_n() {
  static size_t n = 0;
  return n;
}
inline void stream_erase(const void *obj) {
  std::unordered_map<const void *, Stream> &s = streams();
  std::unordered_map<const void *, Stream>::iterator it = s.find(obj);
  if (it == s.end()) return;
  ieee754_mac_free(it->second.mac);
  s.erase(it);
  stream_n() = s.size();
}
inline void stream_drop(const void *obj) {
  if (stream_n()) stream_erase(obj);
}
// the stream of obj, if it still holds val; else none (a stale one is freed)
inline ieee754_mac *stream_get(const void *obj, int64_t val) {
  if (!stream_n()) return 0;
  std::unordered_map<const void *, Stream> &s = streams();
  std::unordered_map<const void *, Stream>::iterator it = s.find(obj);
  if (it == s.end()) return 0;
  if (it->second.val == val) return it->second.mac;
  stream_erase(obj);
  return 0;
}
inline void stream_set(const void *obj, ieee754_mac *mac, int64_t val) {
  Stream &st = streams()[obj];
  if (st.mac && st.mac != mac) ieee754_mac_free(st.mac);
  st.mac = mac;
  st.val = val;
  stream_n() = streams().size();
}

template <class P> class Num;

// a pending product a*b: exact until used
template <class P> struct Prod {
  typedef typename P::word word;
  word a, b;
  Prod(word a_, word b_) : a(a_), b(b_) {}
  word round() const { return P::mul(a, b); }
};

template <class P> class Num {
 public:
  typedef typename P::word word;
  word v;  // the code

  static Num raw(word w) {
    Num r;
    r.v = w;
    return r;
  }

  Num() : v(0) { stream_drop(this); }
  Num(const Num &o) : v(o.v) { stream_drop(this); }
  Num(const Prod<P> &p) : v(p.round()) { stream_drop(this); }
  template <class T, class = typename std::enable_if<std::is_arithmetic<T>::value>::type>
  Num(T x) : v(P::from_double((double)x)) {
    stream_drop(this);
  }
  ~Num() { stream_drop(this); }

  Num &operator=(const Num &o) {
    v = o.v;
    stream_drop(this);
    return *this;
  }
  Num &operator=(const Prod<P> &p) {
    v = p.round();
    stream_drop(this);
    return *this;
  }
  template <class T, class = typename std::enable_if<std::is_arithmetic<T>::value>::type>
  Num &operator=(T x) {
    v = P::from_double((double)x);
    stream_drop(this);
    return *this;
  }

  explicit operator double() const { return P::to_double(v); }
  explicit operator float() const { return (float)P::to_double(v); }
  explicit operator long double() const { return (long double)P::to_double(v); }
  explicit operator int() const { return (int)P::to_double(v); }
  explicit operator long() const { return (long)P::to_double(v); }
  explicit operator long long() const { return (long long)P::to_double(v); }
  explicit operator unsigned() const { return (unsigned)P::to_double(v); }
  explicit operator unsigned long() const { return (unsigned long)P::to_double(v); }
  explicit operator bool() const { return !P::is_zero(v); }

  Num operator-() const { return raw(P::neg(v)); }
  Num operator+() const { return *this; }

  // the MAC: the stream of this number, started from its value
  void mac_push(word a, word b) {
    ieee754_mac *mac = stream_get(this, (int64_t)v);
    if (!mac) {
      mac = P::mac_new();
      if (!P::is_zero(v)) P::mac_push(mac, v, P::one());
    }
    P::mac_push(mac, a, b);
    v = P::mac_value(mac);
    stream_set(this, mac, (int64_t)v);
  }
  Num &operator+=(const Prod<P> &p) {
    mac_push(p.a, p.b);
    return *this;
  }
  Num &operator+=(const Num &y) {
    mac_push(y.v, P::one());
    return *this;
  }
  template <class T, class = typename std::enable_if<std::is_arithmetic<T>::value>::type>
  Num &operator+=(T y) {
    mac_push(P::from_double((double)y), P::one());
    return *this;
  }

  Num &operator-=(const Num &y) {
    v = P::sub(v, y.v);
    stream_drop(this);
    return *this;
  }
  Num &operator-=(const Prod<P> &p) {  // x - a*b, fused
    v = P::fma(P::neg(p.a), p.b, v);
    stream_drop(this);
    return *this;
  }
  Num &operator*=(const Num &y) {
    v = P::mul(v, y.v);
    stream_drop(this);
    return *this;
  }
  Num &operator*=(const Prod<P> &p) { return *this *= Num(p); }
  Num &operator/=(const Num &y) {
    v = P::div(v, y.v);
    stream_drop(this);
    return *this;
  }
  Num &operator/=(const Prod<P> &p) { return *this /= Num(p); }
  template <class T, class = typename std::enable_if<std::is_arithmetic<T>::value>::type>
  Num &operator-=(T y) {
    return *this -= Num(y);
  }
  template <class T, class = typename std::enable_if<std::is_arithmetic<T>::value>::type>
  Num &operator*=(T y) {
    return *this *= Num(y);
  }
  template <class T, class = typename std::enable_if<std::is_arithmetic<T>::value>::type>
  Num &operator/=(T y) {
    return *this /= Num(y);
  }
  Num &operator++() {
    v = P::add(v, P::one());
    stream_drop(this);
    return *this;
  }
  Num &operator--() {
    v = P::sub(v, P::one());
    stream_drop(this);
    return *this;
  }
  Num operator++(int) {
    Num r(*this);
    ++*this;
    return r;
  }
  Num operator--(int) {
    Num r(*this);
    --*this;
    return r;
  }
};

// A built-in operand is first rounded to the format
template <class P, class T, bool = std::is_arithmetic<T>::value> struct Arith {};
template <class P, class T> struct Arith<P, T, true> {
  typedef Num<P> num;
  typedef Prod<P> prod;
  typedef bool boolean;
};

// Products: pending
template <class P> inline Prod<P> operator*(const Num<P> &a, const Num<P> &b) { return Prod<P>(a.v, b.v); }
template <class P, class T> inline typename Arith<P, T>::prod operator*(const Num<P> &a, T b) {
  return Prod<P>(a.v, P::from_double((double)b));
}
template <class P, class T> inline typename Arith<P, T>::prod operator*(T a, const Num<P> &b) {
  return Prod<P>(P::from_double((double)a), b.v);
}
// a product of a rounded product
template <class P> inline Prod<P> operator*(const Prod<P> &p, const Num<P> &b) { return Prod<P>(p.round(), b.v); }
template <class P> inline Prod<P> operator*(const Num<P> &a, const Prod<P> &p) { return Prod<P>(a.v, p.round()); }
template <class P> inline Prod<P> operator*(const Prod<P> &p, const Prod<P> &q) { return Prod<P>(p.round(), q.round()); }
template <class P, class T> inline typename Arith<P, T>::prod operator*(const Prod<P> &p, T b) {
  return Prod<P>(p.round(), P::from_double((double)b));
}
template <class P, class T> inline typename Arith<P, T>::prod operator*(T a, const Prod<P> &p) {
  return Prod<P>(P::from_double((double)a), p.round());
}
template <class P> inline Prod<P> operator-(const Prod<P> &p) { return Prod<P>(P::neg(p.a), p.b); }
template <class P> inline Prod<P> operator+(const Prod<P> &p) { return p; }

// Sums and differences: rounded once; with a product, fused
template <class P> inline Num<P> operator+(const Num<P> &a, const Num<P> &b) { return Num<P>::raw(P::add(a.v, b.v)); }
template <class P> inline Num<P> operator-(const Num<P> &a, const Num<P> &b) { return Num<P>::raw(P::sub(a.v, b.v)); }
template <class P> inline Num<P> operator+(const Prod<P> &p, const Num<P> &c) { return Num<P>::raw(P::fma(p.a, p.b, c.v)); }
template <class P> inline Num<P> operator+(const Num<P> &c, const Prod<P> &p) { return Num<P>::raw(P::fma(p.a, p.b, c.v)); }
template <class P> inline Num<P> operator-(const Prod<P> &p, const Num<P> &c) {
  return Num<P>::raw(P::fma(p.a, p.b, P::neg(c.v)));
}
template <class P> inline Num<P> operator-(const Num<P> &c, const Prod<P> &p) {
  return Num<P>::raw(P::fma(P::neg(p.a), p.b, c.v));
}
template <class P> inline Num<P> operator+(const Prod<P> &p, const Prod<P> &q) { return p + Num<P>(q); }
template <class P> inline Num<P> operator-(const Prod<P> &p, const Prod<P> &q) { return p - Num<P>(q); }
#define EMU_MIX(op)                                                                                 \
  template <class P, class T> inline typename Arith<P, T>::num operator op(const Num<P> &a, T b) {  \
    return a op Num<P>(b);                                                                          \
  }                                                                                                 \
  template <class P, class T> inline typename Arith<P, T>::num operator op(T a, const Num<P> &b) {  \
    return Num<P>(a) op b;                                                                          \
  }                                                                                                 \
  template <class P, class T> inline typename Arith<P, T>::num operator op(const Prod<P> &a, T b) { \
    return a op Num<P>(b);                                                                          \
  }                                                                                                 \
  template <class P, class T> inline typename Arith<P, T>::num operator op(T a, const Prod<P> &b) { \
    return Num<P>(a) op b;                                                                          \
  }
EMU_MIX(+)
EMU_MIX(-)
#undef EMU_MIX

// Quotients
template <class P> inline Num<P> operator/(const Num<P> &a, const Num<P> &b) { return Num<P>::raw(P::div(a.v, b.v)); }
template <class P> inline Num<P> operator/(const Prod<P> &a, const Num<P> &b) { return Num<P>(a) / b; }
template <class P> inline Num<P> operator/(const Num<P> &a, const Prod<P> &b) { return a / Num<P>(b); }
template <class P> inline Num<P> operator/(const Prod<P> &a, const Prod<P> &b) { return Num<P>(a) / Num<P>(b); }
template <class P, class T> inline typename Arith<P, T>::num operator/(const Num<P> &a, T b) { return a / Num<P>(b); }
template <class P, class T> inline typename Arith<P, T>::num operator/(T a, const Num<P> &b) { return Num<P>(a) / b; }
template <class P, class T> inline typename Arith<P, T>::num operator/(const Prod<P> &a, T b) {
  return Num<P>(a) / Num<P>(b);
}
template <class P, class T> inline typename Arith<P, T>::num operator/(T a, const Prod<P> &b) {
  return Num<P>(a) / Num<P>(b);
}

// Comparisons: of the codes as the family orders them (P::lt, P::eq); with a built-in value,
// of the format's value and the built-in one as doubles
template <class P> inline bool operator<(const Num<P> &a, const Num<P> &b) { return P::lt(a.v, b.v); }
template <class P> inline bool operator>(const Num<P> &a, const Num<P> &b) { return P::lt(b.v, a.v); }
template <class P> inline bool operator<=(const Num<P> &a, const Num<P> &b) { return P::le(a.v, b.v); }
template <class P> inline bool operator>=(const Num<P> &a, const Num<P> &b) { return P::le(b.v, a.v); }
template <class P> inline bool operator==(const Num<P> &a, const Num<P> &b) { return P::eq(a.v, b.v); }
template <class P> inline bool operator!=(const Num<P> &a, const Num<P> &b) { return !P::eq(a.v, b.v); }
#define EMU_CMP(op)                                                                                       \
  template <class P, class T> inline typename Arith<P, T>::boolean operator op(const Num<P> &a, T b) {    \
    return P::to_double(a.v) op(double) b;                                                                \
  }                                                                                                       \
  template <class P, class T> inline typename Arith<P, T>::boolean operator op(T a, const Num<P> &b) {    \
    return (double)a op P::to_double(b.v);                                                                \
  }                                                                                                       \
  template <class P> inline bool operator op(const Prod<P> &a, const Num<P> &b) { return Num<P>(a) op b; } \
  template <class P> inline bool operator op(const Num<P> &a, const Prod<P> &b) { return a op Num<P>(b); } \
  template <class P> inline bool operator op(const Prod<P> &a, const Prod<P> &b) {                        \
    return Num<P>(a) op Num<P>(b);                                                                        \
  }                                                                                                       \
  template <class P, class T> inline typename Arith<P, T>::boolean operator op(const Prod<P> &a, T b) {   \
    return Num<P>(a) op b;                                                                                \
  }                                                                                                       \
  template <class P, class T> inline typename Arith<P, T>::boolean operator op(T a, const Prod<P> &b) {   \
    return a op Num<P>(b);                                                                                \
  }
EMU_CMP(<)
EMU_CMP(>)
EMU_CMP(<=)
EMU_CMP(>=)
EMU_CMP(==)
EMU_CMP(!=)
#undef EMU_CMP

// Built-in variables updated with a number keep their own type (as in double code)
#define EMU_CA(op)                                                                                     \
  template <class P, class T> inline typename std::enable_if<std::is_arithmetic<T>::value, T &>::type \
  operator op##=(T &a, const Num<P> &b) {                                                              \
    a = (T)((double)a op P::to_double(b.v));                                                           \
    return a;                                                                                          \
  }
EMU_CA(+)
EMU_CA(-)
EMU_CA(*)
EMU_CA(/)
#undef EMU_CA

//
// Functions
//
template <class P> inline Num<P> fma(const Num<P> &a, const Num<P> &b, const Num<P> &c) {
  return Num<P>::raw(P::fma(a.v, b.v, c.v));
}
template <class P> inline Num<P> sqrt(const Num<P> &a) { return Num<P>::raw(P::sqrt(a.v)); }
template <class P> inline Num<P> sqrt(const Prod<P> &a) { return sqrt(Num<P>(a)); }
template <class P> inline Num<P> fabs(const Num<P> &a) { return P::neg_sign(a.v) ? -a : a; }
template <class P> inline Num<P> abs(const Num<P> &a) { return fabs(a); }
template <class P> inline Num<P> fmin(const Num<P> &a, const Num<P> &b) { return b < a ? b : a; }
template <class P> inline Num<P> fmax(const Num<P> &a, const Num<P> &b) { return a < b ? b : a; }
template <class P> inline bool isnan(const Num<P> &a) { return std::isnan(P::to_double(a.v)); }
template <class P> inline bool isinf(const Num<P> &a) { return std::isinf(P::to_double(a.v)); }
template <class P> inline bool isfinite(const Num<P> &a) { return std::isfinite(P::to_double(a.v)); }
template <class P> inline Num<P> frexp(const Num<P> &a, int *e) { return Num<P>(std::frexp(P::to_double(a.v), e)); }
template <class P> inline Num<P> ldexp(const Num<P> &a, int e) { return Num<P>(std::ldexp(P::to_double(a.v), e)); }
// integer powers as rounded products
template <class P> inline Num<P> pow(const Num<P> &a, int n) {
  if (n < 0) return Num<P>(1.0) / pow(a, -n);
  Num<P> r(1.0), b = a;
  for (; n; n >>= 1) {
    if (n & 1) r = r * b;
    if (n > 1) b = b * b;
  }
  return r;
}
#define EMU_F1(fn) \
  template <class P> inline Num<P> fn(const Num<P> &a) { return Num<P>(std::fn(P::to_double(a.v))); }
EMU_F1(sin) EMU_F1(cos) EMU_F1(tan) EMU_F1(asin) EMU_F1(acos) EMU_F1(atan) EMU_F1(exp) EMU_F1(exp2)
EMU_F1(expm1) EMU_F1(log) EMU_F1(log2) EMU_F1(log10) EMU_F1(log1p) EMU_F1(cbrt) EMU_F1(floor) EMU_F1(ceil)
EMU_F1(round) EMU_F1(trunc) EMU_F1(sinh) EMU_F1(cosh) EMU_F1(tanh) EMU_F1(asinh) EMU_F1(acosh) EMU_F1(atanh)
#undef EMU_F1
#define EMU_F2(fn)                                                                                        \
  template <class P> inline Num<P> fn(const Num<P> &a, const Num<P> &b) {                                 \
    return Num<P>(std::fn(P::to_double(a.v), P::to_double(b.v)));                                         \
  }                                                                                                       \
  template <class P, class T> inline typename Arith<P, T>::num fn(const Num<P> &a, T b) {                 \
    return Num<P>(std::fn(P::to_double(a.v), (double)b));                                                 \
  }                                                                                                       \
  template <class P, class T> inline typename Arith<P, T>::num fn(T a, const Num<P> &b) {                 \
    return Num<P>(std::fn((double)a, P::to_double(b.v)));                                                 \
  }
EMU_F2(atan2) EMU_F2(fmod) EMU_F2(hypot) EMU_F2(pow)
#undef EMU_F2

template <class P> inline std::ostream &operator<<(std::ostream &os, const Num<P> &a) { return os << P::to_double(a.v); }
template <class P> inline std::ostream &operator<<(std::ostream &os, const Prod<P> &a) { return os << Num<P>(a); }
template <class P> inline std::istream &operator>>(std::istream &is, Num<P> &a) {
  double x;
  if (is >> x) a = Num<P>(x);
  return is;
}

//
// IEEE 754: Float's units (ieee754_model.h): add, sub, mul, div, sqrt, ffma and fmac, each
// pack_raw of the core's raw result. KIND: the special values (IEEE754_SPECIAL_*), by default
// those of the OCP formats below 9 bits (E4M3: no infinities, one NaN). The MAC: fmac with
// no left guard bits and RG right guard bits.
//
// Calls are parenthesized: other libraries' headers define function-like macros of these names.
//
template <int DW, int EW, int KIND = (DW < 8 ? IEEE754_SPECIAL_FINITE : DW == 8 && EW == 4 ? IEEE754_SPECIAL_FN
                                                                                           : IEEE754_SPECIAL_IEEE),
          int RG = 0>
struct Ieee {
  typedef int64_t word;  // the encoding, in the low DW bits
  static const int dw = DW, ew = EW;
  struct Kind {  // the special values of the format, for one call
    Kind() {
      if (KIND != IEEE754_SPECIAL_IEEE) ieee754_set_special(KIND);
    }
    ~Kind() {
      if (KIND != IEEE754_SPECIAL_IEEE) ieee754_set_special(IEEE754_SPECIAL_IEEE);
    }
  };
  static word from_double(double d) {
    Kind k;
    return (word)(ieee754_from_double)(d, DW, EW);
  }
  static double to_double(word a) {
    Kind k;
    return (ieee754_to_double)((uint64_t)a, DW, EW);
  }
  static word add(word a, word b) {
    Kind k;
    return (word)(ieee754_add)((uint64_t)a, (uint64_t)b, DW, EW);
  }
  static word sub(word a, word b) {
    Kind k;
    return (word)(ieee754_sub)((uint64_t)a, (uint64_t)b, DW, EW);
  }
  static word mul(word a, word b) {
    Kind k;
    return (word)(ieee754_mul)((uint64_t)a, (uint64_t)b, DW, EW);
  }
  static word div(word a, word b) {
    Kind k;
    return (word)(ieee754_div)((uint64_t)a, (uint64_t)b, DW, EW);
  }
  static word sqrt(word a) {
    Kind k;
    int s;
    uint64_t e;
    ieee754_u128 m;
    unsigned f = (ieee754_sqrt_raw)((uint64_t)a, DW, EW, &s, &e, &m);
    return (word)(ieee754_pack_raw)(f, s, e, m, DW, EW);
  }
  static word fma(word a, word b, word c) {
    Kind k;
    return (word)(ieee754_fma)((uint64_t)a, (uint64_t)b, (uint64_t)c, DW, EW);
  }
  static word neg(word a) { return a ^ ((word)1 << (DW - 1)); }
  static bool neg_sign(word a) { return (a >> (DW - 1)) & 1; }
  static bool is_zero(word a) { return !(a & (word)((~0ull) >> (65 - DW))); }
  static bool lt(word a, word b) { return to_double(a) < to_double(b); }
  static bool le(word a, word b) { return to_double(a) <= to_double(b); }
  static bool eq(word a, word b) { return to_double(a) == to_double(b); }
  static word one() { return (word)(((1ull << (EW - 1)) - 1) << (DW - EW - 1)); }
  static ieee754_mac *mac_new() {
    Kind k;
    return (ieee754_mac_new)(DW, EW, 0, RG);
  }
  static void mac_push(ieee754_mac *mac, word a, word b) { (ieee754_mac_push)(mac, (uint64_t)a, (uint64_t)b); }
  static word mac_value(const ieee754_mac *mac) {
    Kind k;
    int s;
    uint64_t e;
    ieee754_u128 m;
    unsigned f = (ieee754_mac_peek_raw)(mac, &s, &e, &m);
    return (word)(ieee754_pack_raw)(f, s, e, m, DW, EW);
  }
};

typedef Num<Ieee<16, 5> > binary16;
typedef Num<Ieee<16, 8> > bfloat16;
typedef Num<Ieee<32, 8> > binary32;
typedef Num<Ieee<8, 4> > e4m3;
typedef Num<Ieee<8, 5> > e5m2;

}  // namespace emu

#endif
