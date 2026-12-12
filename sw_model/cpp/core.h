// emu::core: Float's cores as header-only templates of their geometry, for the number types
// of other formats (emu.h's policies): operands unpacked as the RTL cores take them (fadd_core,
// fmul_core, fdivsqrt, ffma, fmac_core: sign, exponent and significand with the special flags,
// straight from the format's unpack), results before rounding in the convention of
// ieee754_mac_result_raw, bit for bit those of the C model's ieee754_*_raw
// (sw_model/c/ieee754_model.c, of which this is a transcription); and the IEEE formats' unpack
// and pack. MW: the significand's width (precision, the hidden bit included), EW: the exponent's;
// the arithmetic is 64-bit where the geometry fits (precisions up to 30), else 128-bit.
//
//   emu::core::Op     an unpacked operand: nan, inf, zero, sign, the biased exponent (1 for
//                     zeros and subnormals) and the significand (the hidden bit at MW - 1)
//   emu::core::Raw    a result before rounding: the special flags {+0, -0, -inf, +inf, NaN}
//                     (bits 4 to 0), the sign, the exponent (EW + 2 bits, two's complement,
//                     biased), the significand (MW + 3 bits, the last one sticky; the two's
//                     complement of the magnitude when the sign is 1)
//   emu::core::Core<MW, EW>::add, sub, mul, div, sqrt, fma (exact a*b + c)
//   emu::core::Mac<MW, EW, RG, LOOP1, SUBN>  Float's fmac (ieee754_mac_set_fast's model): push,
//                     value (the stream's sum before rounding), clear
//   emu::core::IeeeCodec<DW, EW, KIND>::unpack, pack (an IEEE 754 or OCP FP8 encoding)
//
// No IEEE exception flags (the number types have none).

#ifndef EMU_CORE_H
#define EMU_CORE_H

#include <cstdint>
#include <type_traits>

#include "ieee754_model.h"

namespace emu {
namespace core {

typedef unsigned __int128 u128;

enum { RAW_NAN = 1, RAW_PINF = 2, RAW_NINF = 4, RAW_NZERO = 8, RAW_PZERO = 16 };
enum { EXTRA = 3, RAW_MIN_W = 5 };

struct Op {
  bool nan, snan, inf, zero;
  int sign;
  uint64_t exp;
  uint64_t man;
};

struct Raw {
  unsigned flags;
  int sign;
  uint64_t exp;
  uint64_t man;
};

inline int msb(uint64_t x) { return x ? 63 - __builtin_clzll(x) : -1; }
inline int msb(u128 x) {
  uint64_t hi = (uint64_t)(x >> 64), lo = (uint64_t)x;
  return hi ? 127 - __builtin_clzll(hi) : lo ? 63 - __builtin_clzll(lo) : -1;
}
template <class T> inline T msk(int w) {
  return w <= 0 ? T(0) : w >= (int)(8 * sizeof(T)) ? ~T(0) : (T(1) << w) - 1;
}
template <class T> inline T shl(T v, uint64_t s) { return s >= 8 * sizeof(T) ? T(0) : v << s; }
template <class T> inline int count_leading(T data, int width, int symbol) {
  T x = (symbol ? ~data : data) & msk<T>(width);
  return width - 1 - msb(x);
}

inline Raw special(unsigned flags) {
  Raw r = {flags, 0, 0, 0};
  return r;
}

template <int MW, int EW> struct Core {
  static_assert(MW >= 2 && MW <= 60 && EW >= 2 && EW <= 60, "core geometry");
  // FP8: datapaths widened to RAW_MIN_W bits of precision, folded into the sticky bit
  static const int K = MW < RAW_MIN_W ? RAW_MIN_W - MW : 0, WM = MW + K;
  // the widest value: 2 WM + 3 bits (the quotient's numerator)
  typedef typename std::conditional<(2 * WM + 3 <= 64), uint64_t, u128>::type T;
  static const uint64_t BIAS = (1ull << (EW - 1)) - 1, EXP_MASK = (1ull << (EW + 2)) - 1,
                        FIELD_MASK = (1ull << EW) - 1;

  static int exp_negative(uint64_t v) { return (int)((v >> (EW + 1)) & 1); }
  static int64_t exp_signed(uint64_t v) { return exp_negative(v) ? (int64_t)(v | ~EXP_MASK) : (int64_t)v; }

  // norm: a 2 WM-bit significand to WM + 3 bits (sticky), the exponent adjusted
  static void normalize(uint64_t exp_i, T man_i, int inv, uint64_t *exp_o, T *man_o) {
    const int man2_w = 2 * WM;
    const uint64_t rshift_lim = WM + 2;
    uint64_t lsc = (uint64_t)count_leading<T>(man_i, man2_w, inv);
    uint64_t exp_diff = (lsc - exp_i) & EXP_MASK;
    uint64_t exp_diff2 = (0 - exp_i) & EXP_MASK;
    uint64_t lshift = exp_negative(exp_diff) ? lsc : exp_i;
    uint64_t rshift = exp_diff2 > rshift_lim ? rshift_lim : exp_diff2;
    T man_norm;
    if (exp_negative(exp_diff2)) {
      man_norm = shl<T>(man_i, (uint32_t)lshift) & msk<T>(man2_w);
    } else {
      T shifted = man_i >> rshift;
      int sticky = (shifted & 1) != 0 || (man_i & msk<T>((int)rshift)) != 0;
      man_norm = (shifted & ~T(1)) | T(sticky);
    }
    *exp_o = (exp_i + (~lshift & EXP_MASK) + 2) & EXP_MASK;
    T top = (man_norm >> (WM - 2)) & msk<T>(WM + 2);
    *man_o = (top << 1) | T((man_norm & msk<T>(WM - 2)) != 0);
  }

  // a datapath result in the raw convention (the K widening bits folded into the sticky bit)
  static Raw out(int sign, int inv, uint64_t exp, T man) {
    const int w = WM + EXTRA;
    T m = inv ? (~man & msk<T>(w)) + 1 : man;
    if (m >> w) {
      m = T(1) << (w - 1);
      exp = (exp + 1) & EXP_MASK;
    }
    if (K) m = (m >> K) | T((m & msk<T>(K)) != 0);
    Raw r;
    r.flags = 0;
    r.sign = sign;
    r.exp = exp;
    r.man = (uint64_t)(sign ? (T(0) - m) & msk<T>(MW + EXTRA) : m);
    return r;
  }

  static Raw add(const Op &a, const Op &b) {
    if (a.nan || a.inf || b.nan || b.inf) {
      if (a.nan || b.nan || (a.inf && b.inf && a.sign != b.sign)) return special(RAW_NAN);
      int s = b.inf ? b.sign : a.sign;
      return special(s ? RAW_NINF : RAW_PINF);
    }
    const Op &big = a.exp >= b.exp ? a : b, &small = a.exp >= b.exp ? b : a;
    T big_man = T(big.man) << K, small_man = T(small.man) << K;
    const int sticky_w = WM + 2;
    const uint64_t rshift_lim = (uint64_t)sticky_w & FIELD_MASK;
    uint64_t diff = (big.exp - small.exp) & FIELD_MASK;
    uint64_t rshift = diff > rshift_lim ? rshift_lim : diff;
    T small_in = (small_man << sticky_w) >> rshift;
    int sticky = (small_in & msk<T>(sticky_w - 2)) != 0;
    int subtract = big.sign ^ small.sign;
    T big_inv = big_man << EXTRA;
    if (subtract) big_inv = ~big_inv & msk<T>(WM + EXTRA);
    T small_reg = (((small_in >> (sticky_w - 2)) & msk<T>(WM + EXTRA - 1)) << 1) | T(sticky);
    T big_ext = big_inv | (T(subtract) << (WM + EXTRA));
    T temp = (big_ext + small_reg + T(subtract)) & msk<T>(WM + EXTRA + 1);
    int top = (int)(temp >> (WM + EXTRA)) & 1;
    int res_sign = subtract ? (!big.sign) ^ top : big.sign;
    int res_inv = subtract & top;
    uint64_t exp_norm;
    T man_norm;
    normalize(big.exp, temp << (WM - EXTRA - 1), res_inv, &exp_norm, &man_norm);
    if (!man_norm && !res_inv) {
      if (subtract) return special(0);  // an exact cancellation
      return special(res_sign ? RAW_NZERO : RAW_PZERO);
    }
    return out(res_sign, res_inv, exp_norm, man_norm);
  }

  static Raw sub(const Op &a, Op b) {
    b.sign ^= 1;
    return add(a, b);
  }

  static Raw mul(const Op &a, const Op &b) {
    int sign = a.sign ^ b.sign;
    if (a.nan || a.inf || b.nan || b.inf) {
      if (a.nan || b.nan || a.zero || b.zero) return special(RAW_NAN);
      return special(sign ? RAW_NINF : RAW_PINF);
    }
    uint64_t exponent = (a.exp + b.exp - BIAS) & EXP_MASK;
    uint64_t exp_norm;
    T man_norm;
    normalize(exponent, (T(a.man) << K) * (T(b.man) << K), 0, &exp_norm, &man_norm);
    if (!man_norm) return special(sign ? RAW_NZERO : RAW_PZERO);
    return out(sign, 0, exp_norm, man_norm);
  }

  static Raw div(const Op &a, const Op &b) {
    int sign = a.sign ^ b.sign;
    if (a.nan || a.inf || b.nan || b.inf || b.zero) {
      if (a.nan || b.nan || (a.inf && b.inf) || (a.zero && b.zero)) return special(RAW_NAN);
      if (b.inf) return special(sign ? RAW_NZERO : RAW_PZERO);
      return special(sign ? RAW_NINF : RAW_PINF);
    }
    T am = T(a.man) << K, bm = T(b.man) << K;
    int a_lz = count_leading<T>(am, WM, 0), b_lz = count_leading<T>(bm, WM, 0);
    T a_norm = shl<T>(am, a_lz) & msk<T>(WM), b_norm = shl<T>(bm, b_lz) & msk<T>(WM);
    T dividend = a_norm << (WM + EXTRA);
    T quotient = dividend / b_norm;
    int remainder = dividend % b_norm != 0;
    uint64_t exponent = (a.exp - b.exp + BIAS - (uint64_t)a_lz + (uint64_t)b_lz) & EXP_MASK;
    T top = (quotient >> 1) & msk<T>(WM + EXTRA);
    T low = (quotient & 1) | T(remainder);
    T man = ((top << 1) | low) << (WM - EXTRA - 2);
    uint64_t exp_norm;
    T man_norm;
    normalize(exponent, man, 0, &exp_norm, &man_norm);
    if (!man_norm) return special(sign ? RAW_NZERO : RAW_PZERO);
    return out(sign, 0, exp_norm, man_norm);
  }

  static u128 isqrt(u128 v, int *rem_nz) {
    u128 r = 0, bit = (u128)1 << 126, v0 = v;
    while (bit > v) bit >>= 2;
    while (bit) {
      if (v >= r + bit) {
        v -= r + bit;
        r = (r >> 1) + bit;
      } else {
        r >>= 1;
      }
      bit >>= 2;
    }
    *rem_nz = r * r != v0;
    return r;
  }

  static Raw sqrt(const Op &u) {
    if (u.nan || (u.sign && !u.zero)) return special(RAW_NAN);
    if (u.inf) return special(RAW_PINF);
    if (u.zero) return special(u.sign ? RAW_NZERO : RAW_PZERO);
    u128 um = (u128)u.man << K;
    int lz = count_leading<u128>(um, WM, 0);
    u128 man = um << lz;
    int64_t e = (int64_t)u.exp - lz - (int64_t)BIAS;
    int odd = (int)(e & 1);
    const int t = WM + 2;
    int rem_nz;
    u128 r = isqrt(man << (2 * t - WM + 1 + odd), &rem_nz);
    u128 man_i = (r & ~(u128)1) | (u128)((r & 1) | (u128)rem_nz);
    uint64_t exp_i = (uint64_t)((e - odd) / 2 + (int64_t)BIAS) & EXP_MASK;
    return out_wide(0, exp_i, man_i);
  }
  static Raw out_wide(int sign, uint64_t exp, u128 man) {  // out() of a 128-bit datapath
    const int w = WM + EXTRA;
    u128 m = man;
    if (m >> w) {
      m = (u128)1 << (w - 1);
      exp = (exp + 1) & EXP_MASK;
    }
    if (K) m = (m >> K) | (u128)((m & msk<u128>(K)) != 0);
    Raw r;
    r.flags = 0;
    r.sign = sign;
    r.exp = exp;
    r.man = (uint64_t)(sign ? (0 - m) & msk<u128>(MW + EXTRA) : m);
    return r;
  }

  // the special flags of a term a*b of an fmac stream
  static unsigned term_flags(const Op &a, const Op &b) {
    int nan = a.nan || b.nan || (a.inf && b.zero) || (a.zero && b.inf);
    int inf = (a.inf || b.inf) && !nan;
    int sign = a.sign ^ b.sign;
    int zero = (a.zero || b.zero) && !nan;
    return (unsigned)(zero && !sign) << 4 | (unsigned)(zero && sign) << 3 | (unsigned)(inf && sign) << 2 |
           (unsigned)(inf && !sign) << 1 | (unsigned)nan;
  }

  // a*b + c exact (ffma, fma_raw_fast of the C model: precisions 5 to 30, subnormals on);
  // other precisions on the C model's fmac stream
  static Raw fma(const Op &a, const Op &b, const Op &c) {
    if (MW < RAW_MIN_W || MW > 30 || !ieee754_get_subnormals()) return fma_c(a, b, c);
    Op one = {false, false, false, false, 0, 0, 1ull << (MW - 1)};
    unsigned tp = term_flags(a, b), tc = term_flags(c, one);
    unsigned flags = (tp & tc & 0x18) | ((tp | tc) & 7);
    if (flags) return special(flags);
    const int mw = MW;
    int sp = a.sign ^ b.sign, sc = c.sign;
    u128 p = (a.zero || b.zero) ? 0 : (u128)a.man * b.man;
    u128 cm = c.zero ? 0 : (u128)c.man << (MW - 1);
    int64_t ep = (int64_t)a.exp + (int64_t)b.exp - (int64_t)BIAS, ec = (int64_t)c.exp;
    int s;
    u128 sum;
    int64_t e;
    if (!p || !cm) {
      sum = p ? p : cm;
      s = p ? sp : sc;
      e = p ? ep : ec;
    } else {
      int pbig = ep >= ec;
      u128 big = pbig ? p : cm, small = pbig ? cm : p;
      int sbig = pbig ? sp : sc;
      int64_t d = pbig ? ep - ec : ec - ep;
      if (d > 2 * mw + 3) {
        big <<= 3;
        small = 1;
        e = (pbig ? ep : ec) - 3;
      } else {
        big <<= d;
        e = pbig ? ec : ep;
      }
      if (sp == sc) {
        sum = big + small;
        s = sp;
      } else if (big >= small) {
        sum = big - small;
        s = sbig;
      } else {
        sum = small - big;
        s = !sbig;
      }
    }
    if (!sum) return special(0);
    int t = msb(sum), top = 2 * mw - 1;
    if (t > top) {
      int r = t - top;
      sum = (sum >> r) | (u128)((sum & msk<u128>(r)) != 0);
      e += r;
    }
    uint64_t exp_norm;
    T man_norm;
    normalize((uint64_t)e & EXP_MASK, (T)sum, 0, &exp_norm, &man_norm);
    Raw r = out(s, 0, exp_norm, man_norm);
    if (s && r.man == 1ull << (mw + 2) && exp_signed(r.exp) > 1) {
      r.man = 0;
      r.exp = (r.exp - 1) & EXP_MASK;
    }
    return r;
  }

  // an operand's encoding in the core's IEEE format (for the C model)
  static u128 encode(const Op &a) {
    const int f_w = MW - 1;
    u128 s = (u128)a.sign << (MW + EW - 1);
    if (a.nan) return ((u128)FIELD_MASK << f_w) | msk<u128>(f_w);  // a NaN of IEEE and FN formats
    if (a.inf) return s | ((u128)FIELD_MASK << f_w);
    if (a.zero) return s;
    uint64_t field = (a.man >> f_w) & 1 ? a.exp : 0;
    return s | ((u128)field << f_w) | ((u128)a.man & msk<u128>(f_w));
  }
  static ieee754_unpacked c_op(const Op &a) {
    ieee754_unpacked u;
    u.nan = a.nan, u.snan = a.snan, u.inf = a.inf, u.zero = a.zero, u.sign = a.sign;
    u.exp = a.exp;
    u.man = a.man;
    return u;
  }
  static Raw fma_c(const Op &a, const Op &b, const Op &c) {
    Raw r;
    ieee754_u128 m;
    r.flags = ieee754_fma_raw(encode(a), encode(b), encode(c), MW + EW, EW, &r.sign, &r.exp, &m);
    r.man = (uint64_t)m;
    return r;
  }

};

//
// Float's fmac without its pipeline registers (ieee754_mac_set_fast, the C model's
// mac_fast_push_u and mac_fast_raw): products of unpacked operands into two interleaved
// accumulators (fmac_core.v's two-stage loop) or one (LOOP1: fmac_core1.v), no left guard
// bits, RG right guard bits, the feedback rounded to nearest even, a normalization step of 1,
// subnormal operands (SUBN) or flushed to zero; no statistics. Accumulator words up to 62 bits
// are 64-bit, up to 128 bits 128-bit (as the C model's); wider ones run the C model's MAC.
//
template <int MW, int EW, int RG, bool LOOP1, bool SUBN> struct Mac {
  typedef Core<MW, EW> C;
  static const int ACC_W = 1 + 2 * MW + RG, WORD_W = ACC_W + EXTRA + 1;
  static const bool FIT = WORD_W <= 128;
  typedef typename std::conditional<(WORD_W <= 62), uint64_t, u128>::type W;
  // the accumulator's exponents: EW + 2 bits (7 for the one-cycle loop below EW 5)
  static const int AEW = LOOP1 && EW < 5 ? 5 : EW;
  static const uint64_t AMASK = (1ull << (AEW + 2)) - 1, BIAS = (1ull << (EW - 1)) - 1;
  static const uint64_t EXP_ZERO = (0 - ((1ull << EW) + 2 * (uint64_t)MW)) & AMASK;

  uint64_t exp[2];
  W man[2];
  long n;
  unsigned flags;
  ieee754_mac *c;  // !FIT: the C model's

  Mac() : n(0), flags(0), c(0) {
    exp[0] = exp[1] = 0;
    man[0] = man[1] = 0;
    if (!FIT) {
      c = ieee754_mac_new(MW + EW, EW, 0, RG);
      ieee754_mac_set_subnormals(c, SUBN);
      ieee754_mac_set_loop1(c, LOOP1);
      ieee754_mac_set_fast(c, 1);
    }
  }
  ~Mac() {
    if (c) ieee754_mac_free(c);
  }
  Mac(const Mac &) = delete;
  Mac &operator=(const Mac &) = delete;
  void clear() {
    n = 0;
    flags = 0;
    if (c) ieee754_mac_clear(c);
  }

  static int aneg(uint64_t v) { return (int)((v >> (AEW + 1)) & 1); }
  static int64_t asigned(uint64_t v) { return aneg(v) ? (int64_t)(v | ~AMASK) : (int64_t)v; }
  static W wmask(int w) { return msk<W>(w); }
  static int bit(W v, int i) { return (int)(v >> i) & 1; }
  static int clw(W data, int symbol) { return count_leading<W>(data, WORD_W, symbol); }
  static W srs(W value, uint64_t shift) {  // arithmetic right shift of a WORD_W-bit value
    value &= wmask(WORD_W);
    int negative = bit(value, WORD_W - 1);
    if (shift >= (uint64_t)WORD_W) return negative ? wmask(WORD_W) : W(0);
    W res = value >> shift;
    if (negative) res |= wmask(WORD_W) & ~wmask(WORD_W - (int)shift);
    return res;
  }

  // the accumulator fed back: rounded to nearest even at ACC_W + 1 bits, then one bit right
  // or left, or cleared
  static void feedback(uint64_t acc_exp, W acc, int clr, uint64_t *exp_o, W *man_o) {
    int top = bit(acc, WORD_W - 1), top1 = bit(acc, WORD_W - 2), top2 = bit(acc, WORD_W - 3);
    int ovf = top ^ top1, undf = !(top1 ^ top2) && acc != 0;
    W kept = acc >> EXTRA;
    int first = bit(acc, EXTRA - 1), rest = (acc & wmask(EXTRA - 1)) != 0;
    W fb = kept + W(first & (rest | (int)(kept & 1)));
    if (clr) {
      *exp_o = EXP_ZERO;
      *man_o = 0;
    } else if (ovf) {
      *exp_o = (acc_exp + 1) & AMASK;
      *man_o = (W(top) << (WORD_W - 1)) | (fb << (EXTRA - 1));
    } else if (undf) {  // three equal leading bits: one bit left (the step)
      *exp_o = (acc_exp - 1) & AMASK;
      *man_o = (fb << (EXTRA + 1)) & wmask(WORD_W);
    } else {
      *exp_o = acc_exp;
      *man_o = fb << EXTRA;
    }
  }

  // the drain (no product follows): the accumulator whole, not rounded, with the same shifts
  // (a right shift ORs the bit it drops into the sticky bit): the stream is rounded once, by pack
  static void drain(uint64_t acc_exp, W acc, uint64_t *exp_o, W *man_o) {
    int top = bit(acc, WORD_W - 1), top1 = bit(acc, WORD_W - 2), top2 = bit(acc, WORD_W - 3);
    int ovf = top ^ top1, undf = !(top1 ^ top2) && acc != 0;
    if (ovf) {
      *exp_o = (acc_exp + 1) & AMASK;
      *man_o = (W(top) << (WORD_W - 1)) | (((acc >> 1) | (acc & 1)) & wmask(WORD_W - 1));
    } else if (undf) {
      *exp_o = (acc_exp - 1) & AMASK;
      *man_o = (acc << 1) & wmask(WORD_W);
    } else {
      *exp_o = acc_exp;
      *man_o = acc;
    }
  }

  static void align(uint64_t a_exp, W a_man, int a_neg, uint64_t b_exp, W b_man, uint64_t *exp_o, W *big_o,
                    W *small_o) {
    int comp = asigned(a_exp) >= asigned(b_exp);
    uint64_t small_exp = comp ? b_exp : a_exp;
    W small_man = comp ? b_man : a_man;
    W ones = wmask(WORD_W);
    *exp_o = comp ? a_exp : b_exp;
    *big_o = comp ? (a_neg ? ~a_man & ones : a_man) : b_man;
    uint64_t sticky_w = (uint64_t)(ACC_W + EXTRA + 2) & AMASK;
    uint64_t diff = (*exp_o - small_exp) & AMASK;
    uint64_t shift = diff > sticky_w ? sticky_w : diff;
    W shifted = srs(small_man, shift);
    int low_w = shift > (uint64_t)WORD_W ? WORD_W : (int)shift;
    int sticky = (shifted & 1) || (small_man & wmask(low_w)) != 0;
    *small_o = (shifted & ~W(1)) | W(sticky);
    if (!comp && a_neg) *small_o = ~*small_o & ones;
  }

  // SUBNORMALS 0: a subnormal operand is a zero of its sign
  static Op flush(Op u) {
    if (!SUBN && !u.nan && !u.inf && !((u.man >> (MW - 1)) & 1)) {
      u.man = 0;
      u.zero = true;
    }
    return u;
  }

  void push(Op a, Op b) {
    if (!FIT) {
      ieee754_unpacked ua = C::c_op(a), ub = C::c_op(b);
      ieee754_mac_push_unpacked(c, &ua, &ub);
      return;
    }
    a = flush(a);
    b = flush(b);
    int a_lz = SUBN ? count_leading<uint64_t>(a.man, MW, 0) : 0;
    int b_lz = SUBN ? count_leading<uint64_t>(b.man, MW, 0) : 0;
    uint64_t am = shl<uint64_t>(a.man, a_lz) & msk<uint64_t>(MW), bm = shl<uint64_t>(b.man, b_lz) & msk<uint64_t>(MW);
    int mul_sign = a.sign ^ b.sign;
    uint64_t mul_exp = !(am && bm) ? EXP_ZERO : (a.exp + b.exp - BIAS - (uint64_t)a_lz - (uint64_t)b_lz) & AMASK;
    W product = (W(am) * W(bm)) << (RG + EXTRA);
    int k = LOOP1 ? 0 : (int)(n & 1);
    uint64_t b_exp;
    W b_man, big, small;
    feedback(exp[k], man[k], LOOP1 ? n == 0 : n <= 1, &b_exp, &b_man);
    align(mul_exp, product, mul_sign, b_exp, b_man, &exp[k], &big, &small);
    man[k] = (big + small + W(mul_sign)) & wmask(WORD_W);
    unsigned term = C::term_flags(a, b);
    flags = n ? (flags & term & 0x18) | ((flags | term) & 7) : term;
    n++;
  }

  // the stream's value before rounding (ieee754_mac_peek_raw); the stream goes on
  Raw value() const {
    if (!FIT) {
      Raw r;
      ieee754_u128 m;
      r.flags = ieee754_mac_peek_raw(c, &r.sign, &r.exp, &m);
      r.man = (uint64_t)m;
      return r;
    }
    if (!n) return special(RAW_PZERO);
    uint64_t acc_exp;
    W acc;
    if (LOOP1) {
      acc_exp = exp[0];
      acc = man[0];
    } else {
      uint64_t x_exp = EXP_ZERO, y_exp;
      W x_man = 0, y_man, big, small;
      if (n >= 2) drain(exp[n & 1], man[n & 1], &x_exp, &x_man);
      drain(exp[(n - 1) & 1], man[(n - 1) & 1], &y_exp, &y_man);
      align(x_exp, x_man, 0, y_exp, y_man, &acc_exp, &big, &small);
      acc = (big + small) & wmask(WORD_W);
    }
    // normalization (mac_normalize, no left guard bits)
    Raw r;
    r.flags = flags;
    r.sign = bit(acc, WORD_W - 1);
    const uint64_t exp_min = (0 - 2ull) & AMASK, offset = 4, rshift_lim = MW + 2;
    uint64_t lsc = (uint64_t)clw(acc, r.sign);
    uint64_t exp_diff = (exp_min - acc_exp + lsc) & AMASK;
    uint64_t exp_diff2 = (exp_min - acc_exp) & AMASK;
    uint64_t exp_diff2_1 = (acc_exp - exp_min) & AMASK;
    uint64_t lshift = (aneg(exp_diff) ? lsc : exp_diff2_1) & AMASK;
    uint64_t rshift = exp_diff2 > rshift_lim ? rshift_lim : exp_diff2;
    if (!SUBN) {
      if (!aneg(exp_diff) && exp_diff) {
        r.exp = 0;
        r.man = 0;
        return r;
      }
      lshift = lsc;
    }
    W man_norm;
    if (!SUBN || aneg(exp_diff2)) {
      man_norm = shl<W>(acc, lshift > (uint64_t)WORD_W ? (uint64_t)WORD_W : lshift) & wmask(WORD_W);
    } else {
      W shifted = srs(acc, rshift);
      int sticky = (shifted & 1) || (acc & wmask((int)rshift)) != 0;
      man_norm = (shifted & ~W(1)) | W(sticky);
    }
    uint64_t e = (acc_exp + (~lshift & AMASK) + offset) & AMASK;
    const uint64_t exp_top = (1ull << (EW + 1)) - 1;
    r.exp = (AEW > EW && ((e >> (EW + 1)) || (e & exp_top) == exp_top)) ? exp_top - 1 : e;
    const int low_w = WORD_W - MW - 2;
    uint64_t top = (uint64_t)((man_norm >> low_w) & wmask(MW + 2));
    r.man = (top << 1) | (uint64_t)((man_norm & wmask(low_w)) != 0);
    return r;
  }
};

//
// IEEE 754 encodings (and the OCP FP8 special values: KIND IEEE754_SPECIAL_*)
//
template <int DW, int EW, int KIND> struct IeeeCodec {
  static const int MW = DW - EW, F_W = MW - 1;
  typedef Core<MW, EW> C;
  static const uint64_t FIELD_MASK = (1ull << EW) - 1, EXP_MASK = (1ull << (EW + 2)) - 1;
  static uint64_t dmask() { return DW == 64 ? ~0ull : (1ull << DW) - 1; }
  static uint64_t fmask() { return (1ull << F_W) - 1; }

  static Op unpack(uint64_t bits) {
    Op u;
    uint64_t exp_field = (bits >> F_W) & FIELD_MASK;
    uint64_t fraction = bits & fmask();
    bool exp_ones = exp_field == FIELD_MASK;
    if (KIND == IEEE754_SPECIAL_IEEE) {
      u.nan = exp_ones && fraction != 0;
      u.snan = u.nan && !((fraction >> (F_W - 1)) & 1);
      u.inf = exp_ones && fraction == 0;
    } else {
      u.nan = KIND == IEEE754_SPECIAL_FN && exp_ones && fraction == fmask();
      u.snan = false;
      u.inf = false;
    }
    u.zero = exp_field == 0 && fraction == 0;
    u.sign = (int)(bits >> (DW - 1)) & 1;
    u.exp = exp_field ? exp_field : 1;
    u.man = fraction | ((uint64_t)(exp_field != 0) << F_W);
    return u;
  }

  static uint64_t exp_field_max() { return KIND == IEEE754_SPECIAL_IEEE ? FIELD_MASK - 1 : FIELD_MASK; }
  static uint64_t max_bits(int sign) {
    uint64_t frac = fmask() - (KIND == IEEE754_SPECIAL_FN);
    return ((uint64_t)sign << (DW - 1)) | (exp_field_max() << F_W) | frac;
  }
  static uint64_t nan_bits() {
    if (KIND == IEEE754_SPECIAL_FN) return dmask() >> 1;
    if (KIND == IEEE754_SPECIAL_FINITE) return max_bits(0);
    return (FIELD_MASK << F_W) | (1ull << (F_W - 1));
  }
  static uint64_t inf_bits(int sign) {
    if (KIND != IEEE754_SPECIAL_IEEE) return max_bits(sign);
    return ((uint64_t)sign << (DW - 1)) | (FIELD_MASK << F_W);
  }

  // round (mode rnd) and pack a MW + 3-bit significand (the two's complement of the
  // magnitude when inv)
  static uint64_t round(int rnd, int inv, int nsub, int sign_i, uint64_t exp_i, uint64_t man_i) {
    uint64_t man_inv = inv ? man_i ^ ((1ull << (MW + EXTRA)) - 1) : man_i;
    unsigned grs = (unsigned)(man_inv & 7) + (unsigned)inv;
    int carry = (grs >> 3) & 1, lsb = (int)(man_inv >> 3) & 1, guard = (grs >> 2) & 1, rnd_bit = (grs >> 1) & 1,
        sticky = grs & 1, inexact = guard | rnd_bit | sticky, up;
    switch (rnd) {
      case IEEE754_RTZ: up = 0; break;
      case IEEE754_RDN: up = sign_i && inexact; break;
      case IEEE754_RUP: up = !sign_i && inexact; break;
      case IEEE754_RMM: up = guard; break;
      default: up = guard & (lsb | rnd_bit | sticky); break;
    }
    int round_up = carry | up;
    uint64_t man_rnd = (man_inv >> 3) + (uint64_t)round_up, exp_rnd = exp_i;
    if ((man_rnd >> MW) & 1) {
      man_rnd >>= 1;
      exp_rnd = (exp_i + 1) & EXP_MASK;
    }
    man_rnd &= (1ull << MW) - 1;
    uint64_t exp_max = exp_field_max();
    int ovf = man_rnd != 0 && C::exp_negative((exp_max - exp_rnd) & EXP_MASK);
    ovf |= KIND == IEEE754_SPECIAL_FN && exp_rnd == exp_max && (man_rnd & fmask()) == fmask() && ((man_rnd >> F_W) & 1);
    if (ovf && KIND != IEEE754_SPECIAL_IEEE) return max_bits(sign_i);
    if (ovf) {
      int ovf_inf = rnd == IEEE754_RTZ ? 0 : rnd == IEEE754_RDN ? sign_i : rnd == IEEE754_RUP ? !sign_i : 1;
      exp_rnd = ovf_inf ? FIELD_MASK : exp_max;
      man_rnd = ovf_inf ? 1ull << F_W : (1ull << MW) - 1;
    }
    exp_rnd &= FIELD_MASK;
    int nzero = man_i != 0 || round_up;
    uint64_t exponent = (man_rnd >> F_W) & 1 ? exp_rnd : 0;
    int sign = (nzero || nsub) ? sign_i : rnd == IEEE754_RDN;
    return ((uint64_t)sign << (DW - 1)) | (exponent << F_W) | (man_rnd & fmask());
  }

  static uint64_t pack(const Raw &r, int rnd) {
    if (r.flags & RAW_NAN || (r.flags & (RAW_PINF | RAW_NINF)) == (RAW_PINF | RAW_NINF)) return nan_bits();
    if (r.flags & RAW_NZERO) return 1ull << (DW - 1);
    if (r.flags & RAW_PZERO) return 0;
    if (r.flags) return inf_bits((r.flags >> 2) & 1);
    return round(rnd, r.sign, 0, r.sign, r.exp, r.man);
  }
};

}  // namespace core
}  // namespace emu

#endif
