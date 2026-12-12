#include "ieee754_model.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef unsigned __int128 u128;

enum { EXTRA = 3 };

// Internal exponents: 64-bit words, which hold the exp_w + 2 bits (+ XE) of fmac and ffma
// exponents up to 60 bits
typedef uint64_t exp_t;

typedef struct {
  int data_w;
  int exp_w;
  int man_w;
  int f_w;
  int64_t bias;
  exp_t exp_mask;  // the internal exponent has exp_w + 2 bits
  int special;        // IEEE754_SPECIAL_*
  int subnormals;     // 0: subnormal encodings unpack as zeros (fmac and ffma, SUBNORMALS 0)
} format;

static int special_kind = IEEE754_SPECIAL_IEEE;

void ieee754_set_special(int kind) { special_kind = kind; }

static int subnormal_mode = 1;
void ieee754_set_subnormals(int on) { subnormal_mode = on != 0; }
int ieee754_get_subnormals(void) { return subnormal_mode; }

int ieee754_get_special(void) { return special_kind; }

int ieee754_special_of(int data_w, int exp_w) {
  if (data_w < 8) return IEEE754_SPECIAL_FINITE;
  return data_w == 8 && exp_w == 4 ? IEEE754_SPECIAL_FN : IEEE754_SPECIAL_IEEE;
}

typedef ieee754_unpacked unpacked;  // ieee754_model.h

static u128 mask(int width) {
  if (width <= 0) return 0;
  return width >= 128 ? ~(u128)0 : ((u128)1 << width) - 1;
}

static u128 shift_left(u128 value, uint32_t shift) { return shift >= 128 ? 0 : value << shift; }

// cls: number of leading bits equal to symbol.
// the index of the leading one (-1 for 0)
static inline int msb128(u128 x) {
  uint64_t hi = (uint64_t)(x >> 64), lo = (uint64_t)x;
  return hi ? 127 - __builtin_clzll(hi) : lo ? 63 - __builtin_clzll(lo) : -1;
}

static uint32_t count_leading(u128 data, int width, int symbol) {
  u128 x = (symbol ? ~data : data) & mask(width);
  return (uint32_t)(width - 1 - msb128(x));
}

static format make_format(int data_w, int exp_w) {
  format f;
  f.data_w = data_w;
  f.exp_w = exp_w;
  f.man_w = data_w - exp_w;
  f.f_w = f.man_w - 1;
  f.bias = (int64_t)((1ull << (exp_w - 1)) - 1);
  f.exp_mask = (1ull << (exp_w + 2)) - 1;
  f.special = special_kind;
  f.subnormals = 1;
  return f;
}

static int exp_negative(const format *f, exp_t value) {
  return (int)((value >> (f->exp_w + 1)) & 1);
}

static int64_t exp_signed(const format *f, exp_t value) {
  return exp_negative(f, value) ? (int64_t)(value | ~f->exp_mask) : (int64_t)value;
}

// The largest exponent field of a finite number
static exp_t exp_field_max(const format *f) {
  return f->special == IEEE754_SPECIAL_IEEE ? (1ull << f->exp_w) - 2 : (1ull << f->exp_w) - 1;
}

// The largest finite number of a sign
static u128 max_bits(const format *f, int sign) {
  u128 frac = (u128)mask(f->f_w) - (f->special == IEEE754_SPECIAL_FN);
  return ((u128)sign << (f->data_w - 1)) | ((u128)exp_field_max(f) << f->f_w) | frac;
}

// Without NaN (FINITE), an invalid operation gives the largest finite number
static u128 nan_bits(const format *f) {
  if (f->special == IEEE754_SPECIAL_FN) return (u128)mask(f->data_w - 1);
  if (f->special == IEEE754_SPECIAL_FINITE) return max_bits(f, 0);
  return ((u128)((1ull << f->exp_w) - 1) << f->f_w) | ((u128)1 << (f->f_w - 1));
}

// Without infinities (FN, FINITE), infinity saturates to the largest finite number
static u128 inf_bits(const format *f, int sign) {
  if (f->special != IEEE754_SPECIAL_IEEE) return max_bits(f, sign);
  return ((u128)sign << (f->data_w - 1)) | ((u128)((1ull << f->exp_w) - 1) << f->f_w);
}

static unpacked unpack(const format *f, u128 bits) {
  unpacked u;
  exp_t exp_field = (exp_t)(bits >> f->f_w) & ((1ull << f->exp_w) - 1);
  u128 fraction = bits & (u128)mask(f->f_w);
  int exp_ones = exp_field == (1ull << f->exp_w) - 1;
  if (f->special == IEEE754_SPECIAL_IEEE) {
    u.nan = exp_ones && fraction != 0;
    u.snan = u.nan && !((fraction >> (f->f_w - 1)) & 1);
    u.inf = exp_ones && fraction == 0;
  } else {
    u.nan = f->special == IEEE754_SPECIAL_FN && exp_ones && fraction == (u128)mask(f->f_w);
    u.snan = 0;
    u.inf = 0;
  }
  // SUBNORMALS 0: a subnormal is a zero of its sign
  if (!f->subnormals && exp_field == 0) fraction = 0;
  u.zero = exp_field == 0 && fraction == 0;
  u.sign = (int)(bits >> (f->data_w - 1)) & 1;
  u.exp = exp_field ? exp_field : 1;
  u.man = fraction | ((u128)(exp_field != 0) << f->f_w);
  return u;
}

// norm: reduces a 2*man_w mantissa to man_w + 3 bits and adjusts the exponent.
static void normalize(const format *f, exp_t exp_i, u128 man_i, int inv, exp_t *exp_o,
                      u128 *man_o) {
  int man2_w = 2 * f->man_w;
  exp_t rshift_lim = (exp_t)f->man_w + 2;
  exp_t lsc = count_leading(man_i, man2_w, inv);

  exp_t exp_diff = (lsc - exp_i) & f->exp_mask;
  exp_t exp_diff2 = (0 - exp_i) & f->exp_mask;
  exp_t lshift = exp_negative(f, exp_diff) ? lsc : exp_i;
  exp_t rshift = exp_diff2 > rshift_lim ? rshift_lim : exp_diff2;

  u128 man_norm;
  if (exp_negative(f, exp_diff2)) {
    man_norm = shift_left(man_i, (uint32_t)lshift) & mask(man2_w);
  } else {
    u128 shifted = man_i >> rshift;
    int sticky = (shifted & 1) != 0 || (man_i & mask((int)rshift)) != 0;
    man_norm = (shifted & ~(u128)1) | (u128)sticky;
  }

  *exp_o = (exp_i + (~lshift & f->exp_mask) + 2) & f->exp_mask;
  u128 top = (u128)((man_norm >> (f->man_w - 2)) & mask(f->man_w + 2));
  *man_o = (top << 1) | (u128)((man_norm & mask(f->man_w - 2)) != 0);
}

static int rounding_mode = IEEE754_RNE;
static unsigned exception_flags;

unsigned ieee754_get_flags(void) { return exception_flags; }

void ieee754_clear_flags(void) { exception_flags = 0; }

void ieee754_set_rounding(int mode) { rounding_mode = mode & 7; }

int ieee754_get_rounding(void) { return rounding_mode; }

// round and pack in rounding mode rnd.
static u128 pack(const format *f, int rnd, int inv, int nsub, int sign_i, exp_t exp_i,
                     u128 man_i) {
  // With inv, the magnitude is the inverted mantissa plus one unit of the sticky bit
  u128 man_inv = inv ? man_i ^ (u128)mask(f->man_w + EXTRA) : man_i;
  unsigned grs = (unsigned)(man_inv & 7) + (unsigned)inv;
  int carry = (grs >> 3) & 1;
  int lsb = (int)(man_inv >> 3) & 1;
  int guard = (grs >> 2) & 1;
  int rnd_bit = (grs >> 1) & 1;
  int sticky = grs & 1;
  int inexact = guard | rnd_bit | sticky;

  int up;
  switch (rnd) {
    case IEEE754_RTZ: up = 0; break;
    case IEEE754_RDN: up = sign_i && inexact; break;
    case IEEE754_RUP: up = !sign_i && inexact; break;
    case IEEE754_RMM: up = guard; break;
    default: up = guard & (lsb | rnd_bit | sticky); break;
  }
  int round_up = carry | up;

  // Tininess after rounding: a subnormal mantissa (no hidden bit) that rounding to the
  // precision of the normals (one bit finer, guard its last bit) would not carry up to
  // the smallest normal
  int up_fine;
  switch (rnd) {
    case IEEE754_RTZ: up_fine = 0; break;
    case IEEE754_RDN: up_fine = sign_i && (rnd_bit | sticky); break;
    case IEEE754_RUP: up_fine = !sign_i && (rnd_bit | sticky); break;
    default: up_fine = rnd_bit; break;
  }
  u128 frac_in = (man_inv >> 3) & mask(f->man_w - 1);
  int tiny = !((man_inv >> (f->man_w + 2)) & 1) &&
             !(frac_in == mask(f->man_w - 1) && guard && up_fine);
  if (inexact) exception_flags |= IEEE754_NX;
  if (tiny && inexact) exception_flags |= IEEE754_UF;

  u128 man_rnd = (man_inv >> 3) + (u128)round_up;
  exp_t exp_rnd = exp_i;
  if ((man_rnd >> f->man_w) & 1) {
    man_rnd >>= 1;
    exp_rnd = (exp_i + 1) & f->exp_mask;
  }
  man_rnd &= (u128)mask(f->man_w);

  // Overflow gives infinity, or the largest finite number when the mode rounds toward
  // zero for the sign of the result. A zero mantissa is never an overflow: the exponent
  // of a zero sum can wrap.
  exp_t exp_max = exp_field_max(f);
  int ovf = man_rnd != 0 && exp_negative(f, (exp_max - exp_rnd) & f->exp_mask);
  // FN: the largest exponent with an all-ones fraction is NaN, so it overflows too
  ovf |= f->special == IEEE754_SPECIAL_FN && exp_rnd == exp_max && (man_rnd & mask(f->f_w)) == mask(f->f_w) &&
         (man_rnd >> f->f_w) & 1;
  if (ovf) exception_flags |= IEEE754_OF | IEEE754_NX;
  if (ovf && f->special != IEEE754_SPECIAL_IEEE) return max_bits(f, sign_i);  // saturate
  if (ovf) {
    int ovf_inf = rnd == IEEE754_RTZ ? 0 : rnd == IEEE754_RDN ? sign_i : rnd == IEEE754_RUP ? !sign_i : 1;
    exp_rnd = ovf_inf ? (1ull << f->exp_w) - 1 : exp_max;
    man_rnd = ovf_inf ? (u128)1 << f->f_w : (u128)mask(f->man_w);
  }
  exp_rnd &= (1ull << f->exp_w) - 1;

  int nzero = man_i != 0 || round_up;
  u128 exponent = (man_rnd >> f->f_w) & 1 ? exp_rnd : 0;
  // An exact zero from operands of opposite signs is +0, or -0 when rounding toward -infinity
  int sign = (nzero || nsub) ? sign_i : rnd == IEEE754_RDN;
  return ((u128)sign << (f->data_w - 1)) | (exponent << f->f_w) |
         (man_rnd & (u128)mask(f->f_w));
}

// Raw results: the cores' results before rounding, as ieee754_mac_result_raw gives them:
// the sign, the exponent (exp_w + 2 bits, two's complement) and the significand of
// man_w + 3 bits, the last one sticky (the two's complement of the magnitude when the sign
// is 1, so that pack rounds it with inv = sign); the return value is the special flags
// {+0, -0, -inf, +inf, NaN} (bits 4 to 0), 0 for a number. Flags 0 with a zero significand
// is an exact cancellation (+0, or -0 rounding toward -infinity).
enum { RAW_NAN = 1, RAW_PINF = 2, RAW_NINF = 4, RAW_NZERO = 8, RAW_PZERO = 16 };

// The datapaths of add, mul, div and sqrt take precisions from RAW_MIN_W: narrower formats
// (FP8) run on significands widened by zero bits, folded into the sticky bit at the end
// (the same rounding information: the bits down to the round bit, and the sticky bit)
enum { RAW_MIN_W = 5 };

static int raw_widen(const format *f, format *wf) {
  *wf = *f;
  int k = f->man_w < RAW_MIN_W ? RAW_MIN_W - f->man_w : 0;
  wf->data_w += k;
  wf->man_w += k;
  wf->f_w += k;
  return k;
}

static unsigned raw_special(unsigned flags, int *sign, uint64_t *exp, u128 *man) {
  *sign = 0;
  *exp = 0;
  *man = 0;
  return flags;
}

// A datapath result of the widened format (k extra bits) in the raw convention: sign; inv: man
// is the two's complement of the magnitude; a nonzero magnitude
static unsigned raw_out(const format *f, int k, int sign, int inv, exp_t exp, u128 man, int *sign_o,
                        uint64_t *exp_o, u128 *man_o) {
  int w = f->man_w + k + EXTRA;
  u128 m = inv ? (~man & mask(w)) + 1 : man;
  if (m >> w) {  // the negation carried out: one exponent up
    m = (u128)1 << (w - 1);
    exp = (exp + 1) & f->exp_mask;
  }
  if (k) m = (m >> k) | (u128)((m & mask(k)) != 0);
  *sign_o = sign;
  *exp_o = exp;
  *man_o = sign ? (0 - m) & mask(f->man_w + EXTRA) : m;
  return 0;
}

// Rounds a raw result to the format in mode rnd, as the units' pack
static u128 pack_raw(const format *f, int rnd, unsigned flags, int sign, exp_t exp, u128 man) {
  if (flags & RAW_NAN || (flags & (RAW_PINF | RAW_NINF)) == (RAW_PINF | RAW_NINF)) return nan_bits(f);
  if (flags & RAW_NZERO) return (u128)1 << (f->data_w - 1);
  if (flags & RAW_PZERO) return 0;
  if (flags) return inf_bits(f, (flags >> 2) & 1);
  return pack(f, rnd, sign, 0, sign, exp, man);
}

static unsigned add_raw(const format *f, unpacked a, unpacked b, int *sign_o, uint64_t *exp_o, u128 *man_o) {
  if (a.snan || b.snan || (a.inf && b.inf && a.sign != b.sign)) exception_flags |= IEEE754_NV;
  if (a.nan || a.inf || b.nan || b.inf) {
    if (a.nan || b.nan || (a.inf && b.inf && a.sign != b.sign)) return raw_special(RAW_NAN, sign_o, exp_o, man_o);
    int s = b.inf ? b.sign : a.sign;
    return raw_special(s ? RAW_NINF : RAW_PINF, sign_o, exp_o, man_o);
  }

  const format *nf = f;  // the format; f: its datapath, widened by k bits
  format wf;
  int k = raw_widen(f, &wf);
  f = &wf;
  a.man <<= k;
  b.man <<= k;

  unpacked big = a.exp >= b.exp ? a : b;
  unpacked small = a.exp >= b.exp ? b : a;

  int sticky_w = f->man_w + 2;
  exp_t rshift_lim = (exp_t)sticky_w & ((1ull << f->exp_w) - 1);
  exp_t diff = (big.exp - small.exp) & ((1ull << f->exp_w) - 1);
  exp_t rshift = diff > rshift_lim ? rshift_lim : diff;
  u128 small_in = ((u128)small.man << sticky_w) >> rshift;
  int sticky = (small_in & mask(sticky_w - 2)) != 0;

  int subtract = big.sign ^ small.sign;
  u128 big_inv = (u128)big.man << EXTRA;
  if (subtract) big_inv = ~big_inv & mask(f->man_w + EXTRA);

  u128 small_reg = (((small_in >> (sticky_w - 2)) & mask(f->man_w + EXTRA - 1)) << 1) | (u128)sticky;
  u128 big_ext = big_inv | ((u128)subtract << (f->man_w + EXTRA));
  u128 temp = (big_ext + small_reg + (u128)subtract) & mask(f->man_w + EXTRA + 1);

  int top = (int)(temp >> (f->man_w + EXTRA)) & 1;
  int res_sign = subtract ? (!big.sign) ^ top : big.sign;
  int res_inv = subtract & top;

  exp_t exp_norm;
  u128 man_norm;
  normalize(f, big.exp, temp << (f->man_w - EXTRA - 1), res_inv, &exp_norm, &man_norm);
  if (!man_norm && !res_inv) {
    // zero: two zeros of one sign, or an exact cancellation (rounded by pack)
    if (subtract) return raw_special(0, sign_o, exp_o, man_o);
    return raw_special(res_sign ? RAW_NZERO : RAW_PZERO, sign_o, exp_o, man_o);
  }
  return raw_out(nf, k, res_sign, res_inv, exp_norm, man_norm, sign_o, exp_o, man_o);
}

// noipa: gcc 13.3 at -O2 compiles the zero-product return of mul_raw's .isra clone with
// MMX moves (movq %mm0, movq2dq) and no emms, leaving the x87 tag word full, so the
// caller's later long double arithmetic gives NaN (Float CI, ubuntu-24.04).
__attribute__((noipa)) static unsigned mul_raw(const format *f, unpacked ua, unpacked ub, int *sign_o, uint64_t *exp_o, u128 *man_o) {
  int sign = ua.sign ^ ub.sign;
  if (ua.snan || ub.snan || (ua.inf && ub.zero) || (ua.zero && ub.inf)) exception_flags |= IEEE754_NV;
  if (ua.nan || ua.inf || ub.nan || ub.inf) {
    if (ua.nan || ub.nan || ua.zero || ub.zero) return raw_special(RAW_NAN, sign_o, exp_o, man_o);
    return raw_special(sign ? RAW_NINF : RAW_PINF, sign_o, exp_o, man_o);
  }

  const format *nf = f;  // the format; f: its datapath, widened by k bits
  format wf;
  int k = raw_widen(f, &wf);
  f = &wf;
  exp_t exponent = (ua.exp + ub.exp - (exp_t)f->bias) & f->exp_mask;
  exp_t exp_norm;
  u128 man_norm;
  normalize(f, exponent, (u128)(ua.man << k) * (ub.man << k), 0, &exp_norm, &man_norm);
  if (!man_norm) return raw_special(sign ? RAW_NZERO : RAW_PZERO, sign_o, exp_o, man_o);
  return raw_out(nf, k, sign, 0, exp_norm, man_norm, sign_o, exp_o, man_o);
}

static unsigned div_raw(const format *f, unpacked ua, unpacked ub, int *sign_o, uint64_t *exp_o, u128 *man_o) {
  int sign = ua.sign ^ ub.sign;
  if (ua.snan || ub.snan || (ua.inf && ub.inf) || (ua.zero && ub.zero)) exception_flags |= IEEE754_NV;
  else if (ub.zero && !ua.nan && !ua.inf) exception_flags |= IEEE754_DZ;
  if (ua.nan || ua.inf || ub.nan || ub.inf || ub.zero) {
    if (ua.nan || ub.nan || (ua.inf && ub.inf) || (ua.zero && ub.zero)) return raw_special(RAW_NAN, sign_o, exp_o, man_o);
    if (ub.inf) return raw_special(sign ? RAW_NZERO : RAW_PZERO, sign_o, exp_o, man_o);
    return raw_special(sign ? RAW_NINF : RAW_PINF, sign_o, exp_o, man_o);
  }

  const format *nf = f;  // the format; f: its datapath, widened by k bits
  format wf;
  int k = raw_widen(f, &wf);
  f = &wf;
  ua.man <<= k;
  ub.man <<= k;
  uint32_t a_lz = count_leading(ua.man, f->man_w, 0);
  uint32_t b_lz = count_leading(ub.man, f->man_w, 0);
  u128 a_norm = shift_left(ua.man, a_lz) & mask(f->man_w);
  u128 b_norm = shift_left(ub.man, b_lz) & mask(f->man_w);

  u128 dividend = a_norm << (f->man_w + EXTRA);
  u128 quotient = dividend / b_norm;
  int remainder = dividend % b_norm != 0;

  exp_t exponent = (ua.exp - ub.exp + (exp_t)f->bias - a_lz + b_lz) & f->exp_mask;
  u128 top = (quotient >> 1) & mask(f->man_w + EXTRA);
  u128 low = (quotient & 1) | (u128)remainder;
  u128 man = ((top << 1) | low) << (f->man_w - EXTRA - 2);

  exp_t exp_norm;
  u128 man_norm;
  normalize(f, exponent, man, 0, &exp_norm, &man_norm);
  if (!man_norm) return raw_special(sign ? RAW_NZERO : RAW_PZERO, sign_o, exp_o, man_o);
  return raw_out(nf, k, sign, 0, exp_norm, man_norm, sign_o, exp_o, man_o);
}

uint64_t ieee754_add(uint64_t a, uint64_t b, int data_w, int exp_w) {
  format f = make_format(data_w, exp_w);
  int s;
  uint64_t e;
  u128 m;
  unsigned flags = add_raw(&f, unpack(&f, a), unpack(&f, b), &s, &e, &m);
  return (uint64_t)pack_raw(&f, rounding_mode, flags, s, e, m);
}

uint64_t ieee754_sub(uint64_t a, uint64_t b, int data_w, int exp_w) {
  format f = make_format(data_w, exp_w);
  unpacked ub = unpack(&f, b);
  ub.sign ^= 1;
  int s;
  uint64_t e;
  u128 m;
  unsigned flags = add_raw(&f, unpack(&f, a), ub, &s, &e, &m);
  return (uint64_t)pack_raw(&f, rounding_mode, flags, s, e, m);
}

uint64_t ieee754_mul(uint64_t a, uint64_t b, int data_w, int exp_w) {
  format f = make_format(data_w, exp_w);
  int s;
  uint64_t e;
  u128 m;
  unsigned flags = mul_raw(&f, unpack(&f, a), unpack(&f, b), &s, &e, &m);
  return (uint64_t)pack_raw(&f, rounding_mode, flags, s, e, m);
}

uint64_t ieee754_div(uint64_t a, uint64_t b, int data_w, int exp_w) {
  format f = make_format(data_w, exp_w);
  int s;
  uint64_t e;
  u128 m;
  unsigned flags = div_raw(&f, unpack(&f, a), unpack(&f, b), &s, &e, &m);
  return (uint64_t)pack_raw(&f, rounding_mode, flags, s, e, m);
}

uint64_t ieee754_from_int(uint64_t a, int is_unsigned, int int_w, int data_w, int exp_w) {
  if (!ieee754_format_ok(data_w, exp_w) || int_w < 2 || int_w > 64) return 0;
  format f = make_format(data_w, exp_w);
  uint64_t imask = int_w == 64 ? ~0ull : (1ull << int_w) - 1;
  a &= imask;
  int sign = !is_unsigned && (a >> (int_w - 1)) & 1;
  u128 mag = sign ? (u128)((0 - a) & imask) : (u128)a;
  if (mag == 0) return 0;
  int top = 127;
  while (!((mag >> top) & 1)) top--;
  // the significand (man_w bits) with guard, round and sticky bits below it
  int sh = top - (f.man_w - 1) - 3;  // the low bit of the man_w + 3 bits
  u128 man = sh >= 0 ? (mag >> sh) | (u128)((mag & mask(sh)) != 0) : mag << -sh;
  exp_t exp_i = (exp_t)(f.bias + top);
  return pack(&f, rounding_mode, 0, 1, sign, exp_i, man);
}

uint64_t ieee754_to_int(uint64_t a, int is_unsigned, int int_w, int data_w, int exp_w) {
  if (!ieee754_format_ok(data_w, exp_w) || int_w < 2 || int_w > 64) return 0;
  format f = make_format(data_w, exp_w);
  unpacked u = unpack(&f, a);
  int neg = u.sign && !u.nan;  // a NaN converts as a positive overflow
  int e = (int)((int64_t)u.exp - f.bias);  // the float is u.man * 2**(e - f_w)
  int big = u.nan || u.inf || e >= int_w;
  u128 integer = 0;
  int guard = 0, rnd_bit = 0, sticky = 0;
  if (!big) {
    if (e >= f.f_w) {
      integer = u.man << (e - f.f_w);
    } else {
      int sh = f.f_w - e;  // >= 1
      if (sh < 120) {
        integer = u.man >> sh;
        guard = (int)(u.man >> (sh - 1)) & 1;
        rnd_bit = sh >= 2 && ((u.man >> (sh - 2)) & 1);
        sticky = sh >= 3 && (u.man & mask(sh - 2)) != 0;
      } else {
        sticky = u.man != 0;
      }
    }
  }
  int inexact = guard | rnd_bit | sticky, up;
  switch (rounding_mode) {
    case IEEE754_RTZ: up = 0; break;
    case IEEE754_RDN: up = neg && inexact; break;
    case IEEE754_RUP: up = !neg && inexact; break;
    case IEEE754_RMM: up = guard; break;
    default: up = guard & ((int)(integer & 1) | rnd_bit | sticky); break;
  }
  u128 mag = integer + (u128)up;
  u128 lim = (u128)1 << (int_w - 1);  // 2**(int_w - 1)
  int invalid = is_unsigned ? big || (mag >> int_w) != 0 || (neg && mag != 0)
                            : big || (neg ? mag > lim : mag >= lim);
  uint64_t imask = int_w == 64 ? ~0ull : (1ull << int_w) - 1;
  if (invalid) {
    exception_flags |= IEEE754_NV;
    if (is_unsigned) return neg ? 0 : imask;
    return neg ? (uint64_t)lim : (uint64_t)(lim - 1);
  }
  if (inexact) exception_flags |= IEEE754_NX;
  return (uint64_t)(neg ? (0 - mag) : mag) & imask;
}

static u128 isqrt_u128(u128 v, int *rem_nz) {
  u128 r = 0, bit = (u128)1 << 126;
  u128 v0 = v;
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

static unsigned sqrt_raw(const format *f, unpacked u, int *sign_o, uint64_t *exp_o, u128 *man_o) {
  if (u.snan || (u.sign && !u.zero && !u.nan)) exception_flags |= IEEE754_NV;
  if (u.nan || (u.sign && !u.zero)) return raw_special(RAW_NAN, sign_o, exp_o, man_o);
  if (u.inf) return raw_special(RAW_PINF, sign_o, exp_o, man_o);
  if (u.zero) return raw_special(u.sign ? RAW_NZERO : RAW_PZERO, sign_o, exp_o, man_o);
  const format *nf = f;  // the format; f: its datapath, widened by k bits
  format wf;
  int k = raw_widen(f, &wf);
  f = &wf;
  // normalized significand m in [1,2), units 2^-(man_w-1), and unbiased exponent e
  uint32_t lz = count_leading(u.man << k, f->man_w, 0);
  u128 man = (u.man << k) << lz;
  int64_t e = (int64_t)u.exp - (int64_t)lz - f->bias;
  int odd = (int)(e & 1);  // m' = m 2^odd in [1,4), root sqrt(m') 2^((e - odd)/2)
  // root to T = man_w + 2 fraction bits: isqrt(m' 2^(2T)), m' 2^(2T) = man << (2T - man_w + 1 + odd)
  int t = f->man_w + 2;
  int rem_nz;
  u128 r = isqrt_u128(man << (2 * t - f->man_w + 1 + odd), &rem_nz);
  // r in [2^T, 2^(T+1)): the significand, guard and round, and the sticky bit
  u128 man_i = (r & ~(u128)1) | (u128)((r & 1) | (u128)rem_nz);
  exp_t exp_i = (exp_t)((e - odd) / 2 + f->bias) & f->exp_mask;
  return raw_out(nf, k, 0, 0, exp_i, man_i, sign_o, exp_o, man_o);
}

uint64_t ieee754_sqrt(uint64_t a, int data_w, int exp_w) {
  if (!ieee754_format_ok(data_w, exp_w)) return 0;
  format f = make_format(data_w, exp_w);
  int s;
  uint64_t e;
  u128 m;
  unsigned flags = sqrt_raw(&f, unpack(&f, a), &s, &e, &m);
  return (uint64_t)pack_raw(&f, rounding_mode, flags, s, e, m);
}

int ieee754_format_ok(int data_w, int exp_w) {
  int man_w = data_w - exp_w;
  return data_w <= 64 && exp_w >= 2 && exp_w <= 11 && man_w >= 6 && man_w <= 53;
}

static u128 from_double(format f, double value) {
  uint64_t raw;
  memcpy(&raw, &value, sizeof raw);

  int sign = (int)(raw >> 63);
  int exp_d = (int)(raw >> 52) & 0x7ff;
  uint64_t man = raw & (((uint64_t)1 << 52) - 1);

  if (exp_d == 0x7ff) return man ? nan_bits(&f) : inf_bits(&f, sign);
  u128 sign_bits = (u128)sign << (f.data_w - 1);
  if (exp_d == 0 && man == 0) return sign_bits;

  // man in [2**52, 2**53) with value = man * 2**(exponent - 52)
  int exponent;
  if (exp_d == 0) {
    int lz = (int)count_leading(man, 53, 0);
    man <<= lz;
    exponent = 1 - 1023 - lz;
  } else {
    man |= (uint64_t)1 << 52;
    exponent = exp_d - 1023;
  }

  int64_t exp_field = exponent + f.bias;
  int64_t shift64 = 53 - f.man_w + (exp_field < 1 ? 1 - exp_field : 0);
  int shift = shift64 > 60 ? 60 : (int)shift64;

  u128 kept;
  if (shift <= 0) {  // a format wider than binary64: exact
    kept = (u128)man << -shift;
  } else {
    kept = man >> shift;
    uint64_t rem = man & (((uint64_t)1 << shift) - 1);
    uint64_t half = (uint64_t)1 << (shift - 1);
    if (rem > half || (rem == half && (kept & 1))) kept++;
  }

  if (exp_field < 1) {
    u128 min_normal = (u128)1 << f.f_w;
    u128 field = kept >= min_normal ? min_normal : 0;
    return sign_bits | field | (kept & (min_normal - 1));
  }
  if (kept >> f.man_w) {
    kept >>= 1;
    exp_field++;
  }
  int64_t emax = (int64_t)exp_field_max(&f);
  if (exp_field > emax ||
      (f.special == IEEE754_SPECIAL_FN && exp_field == emax && (kept & mask(f.f_w)) == mask(f.f_w)))
    return inf_bits(&f, sign);
  return sign_bits | ((u128)exp_field << f.f_w) | (kept & mask(f.f_w));
}

uint64_t ieee754_from_double(double value, int data_w, int exp_w) {
  return (uint64_t)from_double(make_format(data_w, exp_w), value);
}

static double to_double(format f, u128 bits) {
  unpacked u = unpack(&f, bits);
  double magnitude;
  if (u.nan) {
    magnitude = NAN;
  } else if (u.inf) {
    magnitude = INFINITY;
  } else {
    // wide (fmac) exponents beyond double's range: ldexp saturates at the clamp
    int64_t e = (int64_t)u.exp - f.bias - f.f_w;
    magnitude = ldexp((double)u.man, e > 100000 ? 100000 : e < -100000 ? -100000 : (int)e);
  }
  return u.sign ? -magnitude : magnitude;
}

double ieee754_to_double(uint64_t bits, int data_w, int exp_w) { return to_double(make_format(data_w, exp_w), bits); }

// fmac formats up to this width have a one-cycle loop (fmac.v)
#define MAC_LOOP1_W 16

// Accumulator words: native 128 bits, and 256 bits for formats up to binary128.
typedef u128 word128;
static inline word128 w128_from(u128 x) { return x; }
static inline int w128_msb(word128 a) { return msb128(a); }
static inline u128 w128_lo(word128 x) { return x; }
static inline word128 w128_add(word128 a, word128 b) { return a + b; }
static inline word128 w128_and(word128 a, word128 b) { return a & b; }
static inline word128 w128_or(word128 a, word128 b) { return a | b; }
static inline word128 w128_not(word128 a) { return ~a; }
static inline word128 w128_shl(word128 a, uint32_t s) { return s >= 128 ? 0 : a << s; }
static inline word128 w128_shr(word128 a, uint32_t s) { return s >= 128 ? 0 : a >> s; }
static inline word128 w128_mask(int width) { return mask(width); }
static inline int w128_bit(word128 a, int i) { return (int)(a >> i) & 1; }
static inline int w128_nz(word128 a) { return a != 0; }
static inline word128 w128_mul(u128 a, u128 b) { return a * b; }

typedef struct {
  u128 lo, hi;
} word256;
static inline word256 w256_from(u128 x) { return (word256){x, 0}; }
static inline int w256_msb(word256 a) { return a.hi ? 128 + msb128(a.hi) : msb128(a.lo); }
static inline u128 w256_lo(word256 x) { return x.lo; }
static inline word256 w256_add(word256 a, word256 b) {
  u128 lo = a.lo + b.lo;
  return (word256){lo, a.hi + b.hi + (lo < a.lo)};
}
static inline word256 w256_and(word256 a, word256 b) { return (word256){a.lo & b.lo, a.hi & b.hi}; }
static inline word256 w256_or(word256 a, word256 b) { return (word256){a.lo | b.lo, a.hi | b.hi}; }
static inline word256 w256_not(word256 a) { return (word256){~a.lo, ~a.hi}; }
static inline word256 w256_shl(word256 a, uint32_t s) {
  if (s >= 256) return (word256){0, 0};
  if (s >= 128) return (word256){0, a.lo << (s - 128)};
  if (s == 0) return a;
  return (word256){a.lo << s, (a.hi << s) | (a.lo >> (128 - s))};
}
static inline word256 w256_shr(word256 a, uint32_t s) {
  if (s >= 256) return (word256){0, 0};
  if (s >= 128) return (word256){a.hi >> (s - 128), 0};
  if (s == 0) return a;
  return (word256){(a.lo >> s) | (a.hi << (128 - s)), a.hi >> s};
}
static inline word256 w256_mask(int width) {
  if (width <= 0) return (word256){0, 0};
  if (width >= 128) return (word256){~(u128)0, mask(width - 128)};
  return (word256){mask(width), 0};
}
static inline int w256_bit(word256 a, int i) {
  return i >= 128 ? (int)(a.hi >> (i - 128)) & 1 : (int)(a.lo >> i) & 1;
}
static inline int w256_nz(word256 a) { return a.lo != 0 || a.hi != 0; }
// a * b for a, b < 2^127
static inline word256 w256_mul(u128 a, u128 b) {
  uint64_t a0 = (uint64_t)a, a1 = (uint64_t)(a >> 64), b0 = (uint64_t)b, b1 = (uint64_t)(b >> 64);
  word256 r = w256_from((u128)a0 * b0);
  r = w256_add(r, w256_shl(w256_from((u128)a0 * b1), 64));
  r = w256_add(r, w256_shl(w256_from((u128)a1 * b0), 64));
  r.hi += (u128)a1 * b1;
  return r;
}

// The parameters of a mac unit, and its statistics
typedef struct {
  format f;
  // the accumulator's exponent: f with exp_w + 2 + xe bits, where xe makes the one-cycle
  // loop (fmac_core1.v) hold the sum of at least 2**16 products of the largest magnitude
  format af;
  int lguard_w;
  int rguard_w;
  int acc_w;
  int word_w;  // acc_w + EXTRA + 1
  exp_t exp_zero;
  int step;  // largest left normalization shift per accumulation (1 in the RTL)
  int loop1;  // one-cycle loop and a single accumulator (fmac_core1.v, small formats)
  int fb;    // feedback rounding (IEEE754_FB_NEAR_EVEN in the RTL)
  int subnormals;  // 0: SUBNORMALS 0 (posit units): no operand normalization, tiny sums flushed
  // statistics for architecture studies: accumulations of products, those that align
  // with a not fully normalized accumulator, and their missing normalization bits
  long stat_accs, stat_lagged, stat_lag_bits;
} mac_cfg;

#define W 128
#include "ieee754_mac.inc"
#undef W
#define W 256
#include "ieee754_mac.inc"
#undef W

struct ieee754_mac {
  mac_cfg c;
  int wide;  // a 256-bit accumulator word
  int pushed;
  int rnd;  // rounding mode at the last product
  int fast;  // the pipeline without its registers (mac_fast_*)
  mac_regs128 r;
  mac_regs256 r2;
  mac_fast128 s;
  mac_fast256 s2;
};

// fmac and ffma also take precisions down to 2 (FP8, FP4), formats up to binary128 and
// exponents up to 60 bits (the cores of other formats, e.g. PT-Float<32,5>'s 33 bits); the
// internal exponents are 64-bit words
static int mac_format_ok(int data_w, int exp_w) {
  int man_w = data_w - exp_w;
  return data_w <= 128 && exp_w >= 2 && exp_w <= 60 && man_w >= 2 && man_w <= 113;
}

// The accumulator's exponent format and the exponent of a zero product: the one-cycle loop
// widens the exponent to 5 bits (fmac_core1.v, XE)
static void mac_set_af(mac_cfg *c) {
  c->af = c->f;
  if (c->loop1 && c->f.exp_w < 5) {
    c->af.exp_w = 5;
    c->af.exp_mask = (1ull << 7) - 1;
  }
  c->exp_zero = (0 - ((1ull << c->f.exp_w) + 2 * (exp_t)c->f.man_w)) & c->af.exp_mask;
}

static int mac_init(ieee754_mac *m, int data_w, int exp_w, int lguard_w, int rguard_w) {
  if (!mac_format_ok(data_w, exp_w) || lguard_w < 0 || rguard_w < 0) return 0;
  int acc_w = lguard_w + 1 + 2 * (data_w - exp_w) + rguard_w;
  if (acc_w + EXTRA + 1 > 256) return 0;

  memset(m, 0, sizeof *m);
  m->c.f = make_format(data_w, exp_w);
  m->c.lguard_w = lguard_w;
  m->c.rguard_w = rguard_w;
  m->c.acc_w = acc_w;
  m->c.word_w = acc_w + EXTRA + 1;
  m->c.step = 1;
  m->c.loop1 = data_w <= MAC_LOOP1_W;
  m->c.fb = IEEE754_FB_NEAR_EVEN;
  m->c.subnormals = subnormal_mode;
  m->c.f.subnormals = subnormal_mode;
  mac_set_af(&m->c);
  m->wide = m->c.word_w > 128;
  return 1;
}

ieee754_mac *ieee754_mac_new(int data_w, int exp_w, int lguard_w, int rguard_w) {
  ieee754_mac *m = malloc(sizeof *m);
  if (m && !mac_init(m, data_w, exp_w, lguard_w, rguard_w)) {
    free(m);
    return NULL;
  }
  return m;
}

void ieee754_mac_free(ieee754_mac *mac) { free(mac); }

void ieee754_mac_clear(ieee754_mac *mac) {
  if (mac->fast) {
    mac->s.n = 0;
    mac->s2.n = 0;
  } else {
    memset(&mac->r, 0, sizeof mac->r);
    memset(&mac->r2, 0, sizeof mac->r2);
  }
  mac->pushed = 0;
}

void ieee754_mac_set_fast(ieee754_mac *mac, int fast) {
  ieee754_mac_clear(mac);
  mac->fast = fast != 0;
  ieee754_mac_clear(mac);
}

ieee754_mac *ieee754_mac_copy(const ieee754_mac *mac) {
  ieee754_mac *m = malloc(sizeof *m);
  if (m) *m = *mac;
  return m;
}

void ieee754_mac_set_step(ieee754_mac *mac, int step) { mac->c.step = step < 1 ? 1 : step; }

void ieee754_mac_set_feedback(ieee754_mac *mac, int fb) { mac->c.fb = fb; }

void ieee754_mac_set_loop1(ieee754_mac *mac, int loop1) {
  mac->c.loop1 = loop1 != 0;
  mac_set_af(&mac->c);
}

void ieee754_mac_set_subnormals(ieee754_mac *mac, int subnormals) {
  mac->c.subnormals = subnormals != 0;
  mac->c.f.subnormals = subnormals != 0;
}

void ieee754_mac_stats(const ieee754_mac *mac, long *accs, long *lagged, long *lag_bits) {
  *accs = mac->c.stat_accs;
  *lagged = mac->c.stat_lagged;
  *lag_bits = mac->c.stat_lag_bits;
}

// an unpacked operand's encoding (unpack's inverse for the operands unpack gives)
static u128 encode(const format *f, unpacked a) {
  u128 s = (u128)a.sign << (f->data_w - 1);
  u128 ones = (u128)((1ull << f->exp_w) - 1) << f->f_w;
  if (a.nan) return ones | mask(f->f_w);  // a NaN of IEEE and FN formats
  if (a.inf) return s | ones;
  if (a.zero) return s;
  exp_t field = (a.man >> f->f_w) & 1 ? a.exp : 0;
  return s | ((u128)field << f->f_w) | (a.man & mask(f->f_w));
}

// SUBNORMALS 0: a subnormal operand is a zero of its sign (as unpack)
static unpacked flush(const format *f, unpacked u) {
  if (!f->subnormals && !u.nan && !u.inf && !((u.man >> f->f_w) & 1)) {
    u.man = 0;
    u.zero = 1;
  }
  return u;
}

void ieee754_mac_push_unpacked(ieee754_mac *mac, const ieee754_unpacked *a, const ieee754_unpacked *b) {
  if (!mac->fast) {
    ieee754_mac_push_w(mac, encode(&mac->c.f, *a), encode(&mac->c.f, *b));
    return;
  }
  unpacked ua = flush(&mac->c.f, *a), ub = flush(&mac->c.f, *b);
  if (mac->wide)
    mac_fast_push_u256(&mac->c, &mac->s2, ua, ub);
  else
    mac_fast_push_u128(&mac->c, &mac->s, ua, ub);
  mac->pushed = 1;
  mac->rnd = rounding_mode;
}

void ieee754_mac_push_w(ieee754_mac *mac, ieee754_u128 a, ieee754_u128 b) {
  if (mac->fast) {
    if (mac->wide)
      mac_fast_push256(&mac->c, &mac->s2, a, b);
    else
      mac_fast_push128(&mac->c, &mac->s, a, b);
  } else if (mac->wide)
    mac_clock256(&mac->c, &mac->r2, 1, a, b);
  else
    mac_clock128(&mac->c, &mac->r, 1, a, b);
  mac->pushed = 1;
  mac->rnd = rounding_mode;
}

unsigned ieee754_mac_result_raw(ieee754_mac *mac, int *sign, uint64_t *exp, ieee754_u128 *man) {
  if (!mac->pushed) {
    *sign = 0, *exp = 0, *man = 0;
    return 16;
  }
  mac->pushed = 0;
  if (mac->fast) {
    unsigned flags = mac->wide ? mac_fast_raw256(&mac->c, &mac->s2, sign, exp, man)
                               : mac_fast_raw128(&mac->c, &mac->s, sign, exp, man);
    mac->s.n = mac->s2.n = 0;
    return flags;
  }
  return mac->wide ? mac_finish_raw256(&mac->c, &mac->r2, sign, exp, man)
                   : mac_finish_raw128(&mac->c, &mac->r, sign, exp, man);
}

ieee754_u128 ieee754_mac_result_w(ieee754_mac *mac) {
  if (!mac->pushed) return 0;
  if (mac->fast) {
    int s;
    uint64_t e;
    u128 m;
    unsigned flags = ieee754_mac_result_raw(mac, &s, &e, &m);
    return pack_raw(&mac->c.f, mac->rnd, flags, s, e, m);
  }
  mac->pushed = 0;
  return mac->wide ? mac_finish256(&mac->c, &mac->r2, mac->rnd) : mac_finish128(&mac->c, &mac->r, mac->rnd);
}

void ieee754_mac_push(ieee754_mac *mac, uint64_t a, uint64_t b) { ieee754_mac_push_w(mac, a, b); }

uint64_t ieee754_mac_result(ieee754_mac *mac) { return (uint64_t)ieee754_mac_result_w(mac); }

ieee754_u128 ieee754_from_double_w(double value, int data_w, int exp_w) {
  return from_double(make_format(data_w, exp_w), value);
}

double ieee754_to_double_w(ieee754_u128 bits, int data_w, int exp_w) {
  return to_double(make_format(data_w, exp_w), bits);
}

// The special flags of a term a*b of an fmac stream (mac_flags)
static unsigned term_flags(unpacked a, unpacked b) {
  int nan = a.nan || b.nan || (a.inf && b.zero) || (a.zero && b.inf);
  int inf = (a.inf || b.inf) && !nan;
  int sign = a.sign ^ b.sign;
  int zero = (a.zero || b.zero) && !nan;
  return (unsigned)(zero && !sign) << 4 | (unsigned)(zero && sign) << 3 | (unsigned)(inf && sign) << 2 |
         (unsigned)(inf && !sign) << 1 | (unsigned)nan;
}

// a*b + c exact for precisions 5 to 30 (the aligned sum fits 128 bits), the same raw result as
// the stream a*b, c*1.0 (fma_raw_mac), without the pipeline: the terms X 2^(E - bias - 2 f_w),
// added exactly, or with the smaller one as a sticky bit below the larger one when it is more
// than 2 man_w + 3 bits below; then reduced to 2 man_w bits (a sticky bit) for normalize
static unsigned fma_raw_fast(const format *f, unpacked ua, unpacked ub, unpacked uc, int *sign_o, uint64_t *exp_o,
                             u128 *man_o) {
  unpacked one = {0};
  one.man = (u128)1 << f->f_w;
  unsigned tp = term_flags(ua, ub), tc = term_flags(uc, one);
  unsigned flags = (tp & tc & 0x18) | ((tp | tc) & 7);
  if (flags) return raw_special(flags, sign_o, exp_o, man_o);
  int mw = f->man_w;
  int sp = ua.sign ^ ub.sign, sc = uc.sign;
  u128 p = (ua.zero || ub.zero) ? 0 : ua.man * ub.man;
  u128 c = uc.zero ? 0 : uc.man << f->f_w;
  int64_t ep = (int64_t)ua.exp + (int64_t)ub.exp - f->bias, ec = (int64_t)uc.exp;
  int s;
  u128 sum;
  int64_t e;
  if (!p || !c) {
    sum = p ? p : c;
    s = p ? sp : sc;
    e = p ? ep : ec;
  } else {
    int pbig = ep >= ec;
    u128 big = pbig ? p : c, small = pbig ? c : p;
    int sbig = pbig ? sp : sc;
    int64_t d = pbig ? ep - ec : ec - ep;
    int64_t lim = 2 * mw + 3;
    if (d > lim) {  // the smaller term: a sticky bit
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
  if (!sum) return raw_special(0, sign_o, exp_o, man_o);  // an exact cancellation
  int t = msb128(sum), top = 2 * mw - 1;
  if (t > top) {
    int r = t - top;
    sum = (sum >> r) | (u128)((sum & mask(r)) != 0);
    e += r;
  }
  exp_t exp_norm;
  u128 man_norm;
  normalize(f, (exp_t)e & f->exp_mask, sum, 0, &exp_norm, &man_norm);
  raw_out(f, 0, s, 0, exp_norm, man_norm, sign_o, exp_o, man_o);
  // the fmac's form of a negative power of two: the two's complement of 2^(precision + 3),
  // 0, one exponent down, above the smallest normal exponent
  if (s && *man_o == (u128)1 << (mw + 2) && exp_signed(f, *exp_o) > 1) {
    *man_o = 0;
    *exp_o = (*exp_o - 1) & f->exp_mask;
  }
  return 0;
}

// ffma computes a*b + c correctly rounded, as the two-product stream a*b, c*1.0 of fmac
// does with its default guards: the raw result of that stream (fma_raw_fast without the
// pipeline, for precisions 5 to 30 with subnormals)
static unsigned fma_raw_mac(ieee754_mac *m, ieee754_u128 a, ieee754_u128 b, ieee754_u128 c, int *sign,
                            uint64_t *exp, ieee754_u128 *man) {
  ieee754_mac_push_w(m, a, b);
  ieee754_mac_push_w(m, c, (ieee754_u128)m->c.f.bias << m->c.f.f_w);  // c * 1.0
  return ieee754_mac_result_raw(m, sign, exp, man);
}

static int fma_mac_only;  // tests: fma_raw on the fmac model only

static unsigned fma_raw(ieee754_u128 a, ieee754_u128 b, ieee754_u128 c, int data_w, int exp_w, int *sign,
                        uint64_t *exp, ieee754_u128 *man) {
  if (!mac_format_ok(data_w, exp_w)) return raw_special(RAW_NAN, sign, exp, man);
  format f = make_format(data_w, exp_w);
  f.subnormals = subnormal_mode;
  // invalid: a signaling NaN, infinity times zero (even with a quiet NaN addend), or
  // infinities of opposite signs added
  unpacked ua = unpack(&f, a), ub = unpack(&f, b), uc = unpack(&f, c);
  int inf_zero = (ua.inf && ub.zero) || (ua.zero && ub.inf);
  int p_inf = (ua.inf || ub.inf) && !ua.nan && !ub.nan && !inf_zero;
  if (ua.snan || ub.snan || uc.snan || inf_zero || (p_inf && uc.inf && (ua.sign ^ ub.sign) != uc.sign))
    exception_flags |= IEEE754_NV;
  if (!fma_mac_only && subnormal_mode && f.man_w >= RAW_MIN_W && f.man_w <= 30)
    return fma_raw_fast(&f, ua, ub, uc, sign, exp, man);
  ieee754_mac m;
  if (!mac_init(&m, data_w, exp_w, 0, 0)) return raw_special(RAW_NAN, sign, exp, man);
  return fma_raw_mac(&m, a, b, c, sign, exp, man);
}

void ieee754_fma_mac_only(int on) { fma_mac_only = on != 0; }

ieee754_u128 ieee754_fma_w(ieee754_u128 a, ieee754_u128 b, ieee754_u128 c, int data_w, int exp_w) {
  if (!mac_format_ok(data_w, exp_w)) return 0;
  int s;
  uint64_t e;
  u128 m;
  unsigned flags = fma_raw(a, b, c, data_w, exp_w, &s, &e, &m);
  format f = make_format(data_w, exp_w);
  return pack_raw(&f, rounding_mode, flags, s, e, m);
}

uint64_t ieee754_fma(uint64_t a, uint64_t b, uint64_t c, int data_w, int exp_w) {
  return (uint64_t)ieee754_fma_w(a, b, c, data_w, exp_w);
}

// The raw core operations (ieee754_model.h)

int ieee754_raw_format_ok(int data_w, int exp_w) {
  int man_w = data_w - exp_w;
  return data_w <= 128 && exp_w >= 2 && exp_w <= 60 && man_w >= 2 && man_w <= 60;
}

#define RAW_FORMAT()                                                                          \
  if (!ieee754_raw_format_ok(data_w, exp_w)) return raw_special(RAW_NAN, sign, exp, man); \
  format f = make_format(data_w, exp_w)

unsigned ieee754_add_raw(ieee754_u128 a, ieee754_u128 b, int data_w, int exp_w, int *sign, uint64_t *exp,
                         ieee754_u128 *man) {
  RAW_FORMAT();
  return add_raw(&f, unpack(&f, a), unpack(&f, b), sign, exp, man);
}

unsigned ieee754_sub_raw(ieee754_u128 a, ieee754_u128 b, int data_w, int exp_w, int *sign, uint64_t *exp,
                         ieee754_u128 *man) {
  RAW_FORMAT();
  unpacked ub = unpack(&f, b);
  ub.sign ^= 1;
  return add_raw(&f, unpack(&f, a), ub, sign, exp, man);
}

unsigned ieee754_mul_raw(ieee754_u128 a, ieee754_u128 b, int data_w, int exp_w, int *sign, uint64_t *exp,
                         ieee754_u128 *man) {
  RAW_FORMAT();
  return mul_raw(&f, unpack(&f, a), unpack(&f, b), sign, exp, man);
}

unsigned ieee754_div_raw(ieee754_u128 a, ieee754_u128 b, int data_w, int exp_w, int *sign, uint64_t *exp,
                         ieee754_u128 *man) {
  RAW_FORMAT();
  return div_raw(&f, unpack(&f, a), unpack(&f, b), sign, exp, man);
}

unsigned ieee754_sqrt_raw(ieee754_u128 a, int data_w, int exp_w, int *sign, uint64_t *exp, ieee754_u128 *man) {
  RAW_FORMAT();
  return sqrt_raw(&f, unpack(&f, a), sign, exp, man);
}

unsigned ieee754_fma_raw(ieee754_u128 a, ieee754_u128 b, ieee754_u128 c, int data_w, int exp_w, int *sign,
                         uint64_t *exp, ieee754_u128 *man) {
  if (!ieee754_raw_format_ok(data_w, exp_w)) return raw_special(RAW_NAN, sign, exp, man);
  return fma_raw(a, b, c, data_w, exp_w, sign, exp, man);
}

ieee754_u128 ieee754_pack_raw(unsigned flags, int sign, uint64_t exp, ieee754_u128 man, int data_w, int exp_w) {
  format f = make_format(data_w, exp_w);
  return pack_raw(&f, rounding_mode, flags, sign, exp, man);
}

unsigned ieee754_mac_peek_raw(const ieee754_mac *mac, int *sign, uint64_t *exp, ieee754_u128 *man) {
  if (mac->fast) {
    if (!mac->pushed) {
      *sign = 0, *exp = 0, *man = 0;
      return 16;
    }
    return mac->wide ? mac_fast_raw256(&mac->c, &mac->s2, sign, exp, man)
                     : mac_fast_raw128(&mac->c, &mac->s, sign, exp, man);
  }
  ieee754_mac m = *mac;
  return ieee754_mac_result_raw(&m, sign, exp, man);
}
