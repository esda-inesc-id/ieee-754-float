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
// Every policy's MAC has RG = 8 right guard bits by default (the last template parameter), as
// the synthesized units and the batch study (GR = 8).
//
// Semantics (as the hardware's units):
//   - every +, -, *, /, sqrt and conversion rounds once to the format;
//   - a*b is a pending product, exact: an expression's sum of products and other values, with
//     at least one product, is pending (an emu::Sum, terms in order) until used, then rounded
//     once: c + a*b, a*b + c, a*b - c and c - a*b (one product and one value) on Float's ffma
//     core, any other sum (a*b + c*d, a*b + c*d + e, a*b + c + d, ...) on the format's MAC as
//     one stream (Float's fmac core); a product by itself is rounded (Num t = a*b; f(a*b);
//     a*b < c; a*b*c is (a*b rounded)*c); a value plus a value is one rounded add, so
//     a + b + c*d is (a + b) rounded, then fused with c*d;
//   - a pending sum is rounded where it is named: Num t = a*b and auto t = a*b give the same
//     t, as do Num s = a*b + c and auto s = a*b + c (t and s, used later, are their rounded
//     values; a named sum is an emu::Sum, to be passed to functions as a Num);
//   - x += e and x -= e accumulate e in x's own MAC stream (Float's fmac core as the format's
//     MAC unit: a product exactly, any other value as value*1, every term of a pending sum,
//     negated for -=), which persists while x keeps the value the stream gave it; x's value is
//     the stream's sum rounded once; any other write to x (=, *=, /=, ++, --, a constructor)
//     ends the stream;
//   - fma(a, b, c) is a*b + c rounded once;
//   - other library functions (sin, exp, pow, ...) are computed in double and rounded once.
// A pending sum holds up to 16 terms; more go into a MAC stream as they come (a value or a
// sum put before such a sum, c + (...), then comes after its terms).
//
// The compile-time policies run Float's cores as header templates of their geometry (core.h:
// add, sub, mul, div, sqrt, ffma and the fmac without its pipeline registers, bit for bit the
// C model's ieee754_*_raw and ieee754_mac_set_fast), the operands unpacked by the family's
// codec straight into the core's ports and the result rounded by its pack, all specialized to
// the format at compile time, in 64-bit words where the geometry fits. emu::Any keeps the C
// model's raw cores (the format chosen at run time).
//
// Speed (study/emu/results/speed.txt, ns per op): add, mul and div 1.2 to 16x faster than the
// previous libraries (binary16 add 28 vs 86, PT-Float16 54 vs 109, posit16 47 vs 97, takum16
// 46 vs 743); x += a*b 1.1 to 1.5x an add, c + a*b 1.4 to 1.6x, a*b + c*d 2 to 2.4x.

#ifndef EMU_H
#define EMU_H

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <type_traits>
#include <utility>

#include "core.h"
#include "ieee754_model.h"

namespace emu {

//
// A policy's MAC (mac_t, made by mac_new): the C model's (CMac), or a header one (HMac,
// core.h's core::Mac)
//
struct CMac {
  typedef ieee754_mac mac_t;
  static void mac_free(mac_t *m) { ieee754_mac_free(m); }
  static void mac_clear(mac_t *m) { ieee754_mac_clear(m); }
};
template <class M> struct HMac {
  typedef M mac_t;
  static mac_t *mac_new() { return new M(); }
  static void mac_free(mac_t *m) { delete m; }
  static void mac_clear(mac_t *m) { m->clear(); }
};

//
// The MAC streams of += and -=, kept outside the numbers (which stay plain memory, 8 bytes)
// by address, in an open-addressing table; a stream is valid while its number holds the value
// the stream gave it (a number written without the class, by memset or memcpy, starts a new
// stream) in the same format (emu::Any's can change)
//
struct Stream {
  const void *obj;  // 0: a free slot
  void *mac;        // the policy's mac_t
  void (*del)(void *);
  int64_t val;
  long fid;  // the policy's format_id
};
struct StreamTable {
  Stream *t;
  size_t cap, n;  // cap: a power of 2, at most half full
  static size_t hash(const void *p) { return (size_t)(((uintptr_t)p >> 3) * 0x9e3779b97f4a7c15ull >> 20); }
  Stream *find(const void *obj) {
    if (!n) return 0;
    for (size_t i = hash(obj) & (cap - 1);; i = (i + 1) & (cap - 1)) {
      if (t[i].obj == obj) return &t[i];
      if (!t[i].obj) return 0;
    }
  }
  void erase(Stream *s) {  // backward-shift deletion
    s->del(s->mac);
    size_t i = (size_t)(s - t);
    for (size_t j = (i + 1) & (cap - 1); t[j].obj; j = (j + 1) & (cap - 1)) {
      size_t h = hash(t[j].obj) & (cap - 1);
      // t[j] moves into the hole i unless its home h is cyclically in (i, j]
      if ((j > i && (h <= i || h > j)) || (j < i && h <= i && h > j)) {
        t[i] = t[j];
        i = j;
      }
    }
    t[i].obj = 0;
    t[i].mac = 0;
    n--;
  }
  Stream *insert(const void *obj) {
    if (2 * (n + 1) > cap) grow();
    size_t i = hash(obj) & (cap - 1);
    while (t[i].obj) i = (i + 1) & (cap - 1);
    t[i].obj = obj;
    t[i].mac = 0;
    n++;
    return &t[i];
  }
  void grow() {
    Stream *old = t;
    size_t oc = cap;
    cap = cap ? 2 * cap : 64;
    t = (Stream *)std::calloc(cap, sizeof *t);
    n = 0;
    for (size_t k = 0; k < oc; k++)
      if (old[k].obj) *insert(old[k].obj) = old[k];
    std::free(old);
  }
};
inline StreamTable &streams() {
  // never destroyed: numbers of static storage may end after it
  static StreamTable *s = new StreamTable();
  return *s;
}
inline void stream_drop(const void *obj) {
  StreamTable &s = streams();
  if (!s.n) return;
  Stream *st = s.find(obj);
  if (st) s.erase(st);
}
// the stream of obj, if it still holds val in format fid; else none (a stale one is freed)
inline void *stream_get(const void *obj, int64_t val, long fid) {
  StreamTable &s = streams();
  Stream *st = s.find(obj);
  if (!st) return 0;
  if (st->val == val && st->fid == fid) return st->mac;
  s.erase(st);
  return 0;
}
inline void stream_set(const void *obj, void *mac, void (*del)(void *), int64_t val, long fid) {
  StreamTable &s = streams();
  Stream *st = s.find(obj);
  if (!st) st = s.insert(obj);
  st->mac = mac;
  st->del = del;
  st->val = val;
  st->fid = fid;
}
inline size_t stream_count() { return streams().n; }

// a MAC of the policy's format for pending sums, cleared after each (re-made when emu::Any's
// format changes)
template <class P> inline typename P::mac_t *scratch_mac() {
  static typename P::mac_t *m = 0;
  static long id = -1;
  if (id != P::format_id()) {
    if (m) P::mac_free(m);
    m = P::mac_new();
    id = P::format_id();
  }
  return m;
}

template <class P> class Num;

// A pending sum of terms a[i]*b[i] (a value x is the term x*1), in order; move-only
template <class P> class Sum {
 public:
  typedef typename P::word word;
  enum { CAP = 16 };
  word a[CAP], b[CAP];
  int n;
  typename P::mac_t *mac;  // the terms beyond CAP, and those before them (n is then 0)

  Sum(word x, word y) : n(1), mac(0) {
    a[0] = x;
    b[0] = y;
  }
  Sum(Sum &&o) : n(o.n), mac(o.mac) {
    for (int i = 0; i < n; i++) a[i] = o.a[i], b[i] = o.b[i];
    o.mac = 0;
    o.n = 0;
  }
  Sum(const Sum &) = delete;
  Sum &operator=(const Sum &) = delete;
  ~Sum() {
    if (mac) P::mac_free(mac);
  }

  void push(word x, word y) {
    if (!mac && n == CAP) {
      mac = P::mac_new();
      for (int i = 0; i < n; i++) P::mac_push(mac, a[i], b[i]);
      n = 0;
    }
    if (mac)
      P::mac_push(mac, x, y);
    else
      a[n] = x, b[n] = y, n++;
  }
  void push_front(word x, word y) {
    if (mac || n == CAP) return push(x, y);
    for (int i = n; i > 0; i--) a[i] = a[i - 1], b[i] = b[i - 1];
    a[0] = x, b[0] = y, n++;
  }
  void negate() {
    if (mac) {
      word v = value();
      P::mac_free(mac);
      mac = 0;
      n = 1, a[0] = P::neg(v), b[0] = P::one();
      return;
    }
    for (int i = 0; i < n; i++) a[i] = P::neg(a[i]);
  }
  void append(Sum &&o) {
    if (o.mac) return push(o.value(), P::one());
    for (int i = 0; i < o.n; i++) push(o.a[i], o.b[i]);
  }
  void push_front(Sum &&o) {  // o's terms, then this sum's
    if (o.mac || mac || n + o.n > CAP) return push(o.value(), P::one());
    for (int i = n - 1; i >= 0; i--) a[i + o.n] = a[i], b[i + o.n] = b[i];
    for (int i = 0; i < o.n; i++) a[i] = o.a[i], b[i] = o.b[i];
    n += o.n;
  }
  // the sum rounded once
  word value() const {
    if (mac) return P::mac_value(mac);
    if (n == 1) return P::mul(a[0], b[0]);
    if (n == 2 && b[1] == P::one()) return P::fma(a[0], b[0], a[1]);
    if (n == 2 && b[0] == P::one()) return P::fma(a[1], b[1], a[0]);
    typename P::mac_t *m = scratch_mac<P>();
    for (int i = 0; i < n; i++) P::mac_push(m, a[i], b[i]);
    word v = P::mac_value(m);
    P::mac_clear(m);
    return v;
  }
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
  Num(const Sum<P> &s) : v(s.value()) { stream_drop(this); }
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
  Num &operator=(const Sum<P> &s) {
    v = s.value();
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

  // the MAC: the stream of this number, started from its value; terms pushed, then the value
  // read once
  static void mac_del(void *m) { P::mac_free((typename P::mac_t *)m); }
  typename P::mac_t *mac_open() {
    typename P::mac_t *mac = (typename P::mac_t *)stream_get(this, (int64_t)v, P::format_id());
    if (!mac) {
      mac = P::mac_new();
      if (!P::is_zero(v)) P::mac_push(mac, v, P::one());
    }
    return mac;
  }
  void mac_close(typename P::mac_t *mac) {
    v = P::mac_value(mac);
    stream_set(this, mac, mac_del, (int64_t)v, P::format_id());
  }
  void mac_push(word a, word b) {
    typename P::mac_t *mac = mac_open();
    P::mac_push(mac, a, b);
    mac_close(mac);
  }
  void mac_push(const Sum<P> &s, bool neg) {  // the terms of a pending sum
    if (s.mac) return mac_push(neg ? P::neg(s.value()) : s.value(), P::one());
    typename P::mac_t *mac = mac_open();
    for (int i = 0; i < s.n; i++) P::mac_push(mac, neg ? P::neg(s.a[i]) : s.a[i], s.b[i]);
    mac_close(mac);
  }
  Num &operator+=(Sum<P> &&s) {
    mac_push(s, false);
    return *this;
  }
  Num &operator+=(const Sum<P> &s) {  // a named sum: its rounded value
    mac_push(s.value(), P::one());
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
  Num &operator-=(Sum<P> &&s) {
    mac_push(s, true);
    return *this;
  }
  Num &operator-=(const Sum<P> &s) {
    mac_push(P::neg(s.value()), P::one());
    return *this;
  }
  Num &operator-=(const Num &y) {
    mac_push(P::neg(y.v), P::one());
    return *this;
  }
  template <class T, class = typename std::enable_if<std::is_arithmetic<T>::value>::type>
  Num &operator-=(T y) {
    mac_push(P::neg(P::from_double((double)y)), P::one());
    return *this;
  }

  Num &operator*=(const Num &y) {
    v = P::mul(v, y.v);
    stream_drop(this);
    return *this;
  }
  Num &operator*=(const Sum<P> &s) { return *this *= Num(s); }
  Num &operator/=(const Num &y) {
    v = P::div(v, y.v);
    stream_drop(this);
    return *this;
  }
  Num &operator/=(const Sum<P> &s) { return *this /= Num(s); }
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
  typedef Sum<P> sum;
  typedef bool boolean;
};
template <class P, class T> inline typename P::word code(T x) { return P::from_double((double)x); }

// Products: pending; a pending sum times anything is rounded first
template <class P> inline Sum<P> operator*(const Num<P> &a, const Num<P> &b) { return Sum<P>(a.v, b.v); }
template <class P, class T> inline typename Arith<P, T>::sum operator*(const Num<P> &a, T b) {
  return Sum<P>(a.v, code<P>(b));
}
template <class P, class T> inline typename Arith<P, T>::sum operator*(T a, const Num<P> &b) {
  return Sum<P>(code<P>(a), b.v);
}
template <class P> inline Sum<P> operator*(const Sum<P> &s, const Num<P> &b) { return Sum<P>(s.value(), b.v); }
template <class P> inline Sum<P> operator*(const Num<P> &a, const Sum<P> &s) { return Sum<P>(a.v, s.value()); }
template <class P> inline Sum<P> operator*(const Sum<P> &s, const Sum<P> &t) { return Sum<P>(s.value(), t.value()); }
template <class P, class T> inline typename Arith<P, T>::sum operator*(const Sum<P> &s, T b) {
  return Sum<P>(s.value(), code<P>(b));
}
template <class P, class T> inline typename Arith<P, T>::sum operator*(T a, const Sum<P> &s) {
  return Sum<P>(code<P>(a), s.value());
}
template <class P> inline Sum<P> operator-(Sum<P> &&s) {
  s.negate();
  return std::move(s);
}
template <class P> inline Num<P> operator-(const Sum<P> &s) { return Num<P>::raw(P::neg(s.value())); }
template <class P> inline Sum<P> operator+(Sum<P> &&s) { return std::move(s); }
template <class P> inline Num<P> operator+(const Sum<P> &s) { return Num<P>(s); }

// Sums and differences: a value and a value, rounded once; with a pending sum (an rvalue: an
// expression's), its terms extended; a named sum is its rounded value
template <class P> inline Num<P> operator+(const Num<P> &a, const Num<P> &b) { return Num<P>::raw(P::add(a.v, b.v)); }
template <class P> inline Num<P> operator-(const Num<P> &a, const Num<P> &b) { return Num<P>::raw(P::sub(a.v, b.v)); }
template <class P> inline Sum<P> operator+(Sum<P> &&s, const Num<P> &c) {
  s.push(c.v, P::one());
  return std::move(s);
}
template <class P> inline Sum<P> operator-(Sum<P> &&s, const Num<P> &c) {
  s.push(P::neg(c.v), P::one());
  return std::move(s);
}
template <class P> inline Sum<P> operator+(const Num<P> &c, Sum<P> &&s) {
  s.push_front(c.v, P::one());
  return std::move(s);
}
template <class P> inline Sum<P> operator-(const Num<P> &c, Sum<P> &&s) {
  s.negate();
  s.push_front(c.v, P::one());
  return std::move(s);
}
template <class P> inline Sum<P> operator+(Sum<P> &&s, Sum<P> &&t) {
  s.append(std::move(t));
  return std::move(s);
}
template <class P> inline Sum<P> operator-(Sum<P> &&s, Sum<P> &&t) {
  t.negate();
  s.append(std::move(t));
  return std::move(s);
}
template <class P> inline Sum<P> operator+(Sum<P> &&s, const Sum<P> &t) { return std::move(s) + Num<P>(t); }
template <class P> inline Sum<P> operator-(Sum<P> &&s, const Sum<P> &t) { return std::move(s) - Num<P>(t); }
template <class P> inline Sum<P> operator+(const Sum<P> &t, Sum<P> &&s) { return Num<P>(t) + std::move(s); }
template <class P> inline Sum<P> operator-(const Sum<P> &t, Sum<P> &&s) { return Num<P>(t) - std::move(s); }
template <class P> inline Num<P> operator+(const Sum<P> &s, const Num<P> &c) { return Num<P>(s) + c; }
template <class P> inline Num<P> operator-(const Sum<P> &s, const Num<P> &c) { return Num<P>(s) - c; }
template <class P> inline Num<P> operator+(const Num<P> &c, const Sum<P> &s) { return c + Num<P>(s); }
template <class P> inline Num<P> operator-(const Num<P> &c, const Sum<P> &s) { return c - Num<P>(s); }
template <class P> inline Num<P> operator+(const Sum<P> &s, const Sum<P> &t) { return Num<P>(s) + Num<P>(t); }
template <class P> inline Num<P> operator-(const Sum<P> &s, const Sum<P> &t) { return Num<P>(s) - Num<P>(t); }
#define EMU_MIX(op)                                                                                  \
  template <class P, class T> inline typename Arith<P, T>::num operator op(const Num<P> &a, T b) {   \
    return a op Num<P>(b);                                                                           \
  }                                                                                                  \
  template <class P, class T> inline typename Arith<P, T>::num operator op(T a, const Num<P> &b) {   \
    return Num<P>(a) op b;                                                                           \
  }                                                                                                  \
  template <class P, class T> inline typename Arith<P, T>::sum operator op(Sum<P> &&s, T b) {        \
    return std::move(s) op Num<P>(b);                                                                \
  }                                                                                                  \
  template <class P, class T> inline typename Arith<P, T>::sum operator op(T a, Sum<P> &&s) {        \
    return Num<P>(a) op std::move(s);                                                                \
  }                                                                                                  \
  template <class P, class T> inline typename Arith<P, T>::num operator op(const Sum<P> &s, T b) {   \
    return Num<P>(s) op Num<P>(b);                                                                   \
  }                                                                                                  \
  template <class P, class T> inline typename Arith<P, T>::num operator op(T a, const Sum<P> &s) {   \
    return Num<P>(a) op Num<P>(s);                                                                   \
  }
EMU_MIX(+)
EMU_MIX(-)
#undef EMU_MIX

// Quotients
template <class P> inline Num<P> operator/(const Num<P> &a, const Num<P> &b) { return Num<P>::raw(P::div(a.v, b.v)); }
template <class P> inline Num<P> operator/(const Sum<P> &a, const Num<P> &b) { return Num<P>(a) / b; }
template <class P> inline Num<P> operator/(const Num<P> &a, const Sum<P> &b) { return a / Num<P>(b); }
template <class P> inline Num<P> operator/(const Sum<P> &a, const Sum<P> &b) { return Num<P>(a) / Num<P>(b); }
template <class P, class T> inline typename Arith<P, T>::num operator/(const Num<P> &a, T b) { return a / Num<P>(b); }
template <class P, class T> inline typename Arith<P, T>::num operator/(T a, const Num<P> &b) { return Num<P>(a) / b; }
template <class P, class T> inline typename Arith<P, T>::num operator/(const Sum<P> &a, T b) {
  return Num<P>(a) / Num<P>(b);
}
template <class P, class T> inline typename Arith<P, T>::num operator/(T a, const Sum<P> &b) {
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
#define EMU_CMP(op)                                                                                     \
  template <class P, class T> inline typename Arith<P, T>::boolean operator op(const Num<P> &a, T b) {  \
    return P::to_double(a.v) op(double) b;                                                              \
  }                                                                                                     \
  template <class P, class T> inline typename Arith<P, T>::boolean operator op(T a, const Num<P> &b) {  \
    return (double)a op P::to_double(b.v);                                                              \
  }                                                                                                     \
  template <class P> inline bool operator op(const Sum<P> &a, const Num<P> &b) { return Num<P>(a) op b; } \
  template <class P> inline bool operator op(const Num<P> &a, const Sum<P> &b) { return a op Num<P>(b); } \
  template <class P> inline bool operator op(const Sum<P> &a, const Sum<P> &b) {                        \
    return Num<P>(a) op Num<P>(b);                                                                      \
  }                                                                                                     \
  template <class P, class T> inline typename Arith<P, T>::boolean operator op(const Sum<P> &a, T b) {  \
    return Num<P>(a) op b;                                                                              \
  }                                                                                                     \
  template <class P, class T> inline typename Arith<P, T>::boolean operator op(T a, const Sum<P> &b) {  \
    return a op Num<P>(b);                                                                              \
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
template <class P> inline Num<P> sqrt(const Sum<P> &a) { return sqrt(Num<P>(a)); }
template <class P> inline Num<P> fabs(const Num<P> &a) { return P::neg_sign(a.v) ? -a : a; }
template <class P> inline Num<P> abs(const Num<P> &a) { return fabs(a); }
// a pending sum passed to a one-argument function is rounded first, as sqrt's
template <class P> inline Num<P> fabs(const Sum<P> &a) { return fabs(Num<P>(a)); }
template <class P> inline Num<P> abs(const Sum<P> &a) { return fabs(Num<P>(a)); }
template <class P> inline bool isnan(const Sum<P> &a) { return isnan(Num<P>(a)); }
template <class P> inline bool isinf(const Sum<P> &a) { return isinf(Num<P>(a)); }
template <class P> inline bool isfinite(const Sum<P> &a) { return isfinite(Num<P>(a)); }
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
  template <class P> inline Num<P> fn(const Num<P> &a) { return Num<P>(std::fn(P::to_double(a.v))); } \
  template <class P> inline Num<P> fn(const Sum<P> &a) { return fn(Num<P>(a)); }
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
template <class P> inline std::ostream &operator<<(std::ostream &os, const Sum<P> &a) { return os << Num<P>(a); }
template <class P> inline std::istream &operator>>(std::istream &is, Num<P> &a) {
  double x;
  if (is >> x) a = Num<P>(x);
  return is;
}

//
// IEEE 754: Float's cores (core.h, the header transcription of ieee754_model.c's add, sub,
// mul, div, sqrt and ffma cores, with core::IeeeCodec's unpack and pack in the rounding mode
// of ieee754_set_rounding; no exception flags). KIND: the special values
// (IEEE754_SPECIAL_*), by default those of the OCP formats below 9 bits (E4M3: no
// infinities, one NaN). The MAC: fmac with no left guard bits and RG right guard bits
// (default 8), core::Mac, or the C model's when made after ieee754_set_subnormals(0).
//
// Calls are parenthesized: other libraries' headers define function-like macros of these names.
//
template <int DW, int EW, int KIND, int RG> struct IeeeMac {
  core::Mac<DW - EW, EW, RG, (DW <= 16), true> h;
  ieee754_mac *c;  // without subnormals
  IeeeMac() : c(0) {
    if (!(ieee754_get_subnormals)()) {
      if (KIND != IEEE754_SPECIAL_IEEE) ieee754_set_special(KIND);
      c = (ieee754_mac_new)(DW, EW, 0, RG);
      ieee754_mac_set_fast(c, 1);  // the same results, without the pipeline's registers
      if (KIND != IEEE754_SPECIAL_IEEE) ieee754_set_special(IEEE754_SPECIAL_IEEE);
    }
  }
  ~IeeeMac() {
    if (c) ieee754_mac_free(c);
  }
  void clear() {
    h.clear();
    if (c) ieee754_mac_clear(c);
  }
};

template <int DW, int EW, int KIND = (DW < 8 ? IEEE754_SPECIAL_FINITE : DW == 8 && EW == 4 ? IEEE754_SPECIAL_FN
                                                                                           : IEEE754_SPECIAL_IEEE),
          int RG = 8>
struct Ieee : HMac<IeeeMac<DW, EW, KIND, RG> > {
  typedef int64_t word;  // the encoding, in the low DW bits
  typedef core::IeeeCodec<DW, EW, KIND> Codec;
  typedef typename Codec::C Core;
  typedef IeeeMac<DW, EW, KIND, RG> mac_t;
  static const int dw = DW, ew = EW;
  static long format_id() { return 0; }
  struct Kind {  // the special values of the format, for one call of the C model
    Kind() {
      if (KIND != IEEE754_SPECIAL_IEEE) ieee754_set_special(KIND);
    }
    ~Kind() {
      if (KIND != IEEE754_SPECIAL_IEEE) ieee754_set_special(IEEE754_SPECIAL_IEEE);
    }
  };
  static core::Op up(word a) { return Codec::unpack((uint64_t)a); }
  static word pk(const core::Raw &r) { return (word)Codec::pack(r, (ieee754_get_rounding)()); }
  static word from_double(double d) {
    Kind k;
    return (word)(ieee754_from_double)(d, DW, EW);
  }
  static double to_double(word a) {
    Kind k;
    return (ieee754_to_double)((uint64_t)a, DW, EW);
  }
  static word add(word a, word b) { return pk(Core::add(up(a), up(b))); }
  static word sub(word a, word b) { return pk(Core::sub(up(a), up(b))); }
  static word mul(word a, word b) { return pk(Core::mul(up(a), up(b))); }
  static word div(word a, word b) { return pk(Core::div(up(a), up(b))); }
  static word sqrt(word a) { return pk(Core::sqrt(up(a))); }
  static word fma(word a, word b, word c) {
    Kind k;  // below precision 5, the C model's
    return pk(Core::fma(up(a), up(b), up(c)));
  }
  static word neg(word a) { return a ^ ((word)1 << (DW - 1)); }
  static bool neg_sign(word a) { return (a >> (DW - 1)) & 1; }
  static bool is_zero(word a) { return !(a & (word)((~0ull) >> (65 - DW))); }
  static bool lt(word a, word b) { return to_double(a) < to_double(b); }
  static bool le(word a, word b) { return to_double(a) <= to_double(b); }
  static bool eq(word a, word b) { return to_double(a) == to_double(b); }
  static word one() { return (word)(((1ull << (EW - 1)) - 1) << (DW - EW - 1)); }
  static void mac_push(mac_t *mac, word a, word b) {
    if (mac->c)
      (ieee754_mac_push)(mac->c, (uint64_t)a, (uint64_t)b);
    else
      mac->h.push(up(a), up(b));
  }
  static word mac_value(const mac_t *mac) {
    if (!mac->c) return pk(mac->h.value());
    core::Raw r;
    ieee754_u128 m;
    r.flags = (ieee754_mac_peek_raw)(mac->c, &r.sign, &r.exp, &m);
    r.man = (uint64_t)m;
    return pk(r);
  }
};

typedef Num<Ieee<16, 5> > binary16;
typedef Num<Ieee<16, 8> > bfloat16;
typedef Num<Ieee<32, 8> > binary32;
typedef Num<Ieee<8, 4> > e4m3;
typedef Num<Ieee<8, 5> > e5m2;

}  // namespace emu

#endif
