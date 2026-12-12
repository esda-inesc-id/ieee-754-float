// Bit-accurate C model of the IEEE-754 units: fadd, fmul, fdiv, fmac, ffma and fpu.
//
// Operands and results are raw encodings in the low data_w bits of a uint64_t.
// Rounding follows the mode set by ieee754_set_rounding, to nearest ties to even by
// default. The IEEE 754 exceptions raised accumulate in a flag word, as in SoftFloat
// (ieee754_get_flags).
// Every NaN result is the quiet NaN with sign 0 and only the top fraction bit set.
//
// Supported formats: 6 <= data_w - exp_w <= 53, 2 <= exp_w <= 11, data_w <= 64. fmac and ffma
// also take precisions data_w - exp_w from 2 (FP8 E5M2 and E4M3, FP4 E2M1) to 113, with
// 2 <= exp_w <= 60 (the wide exponents of other formats' cores, e.g. PT-Float's) and
// data_w <= 128 (binary128), through the _w functions, whose operands and results are raw
// encodings in the low data_w bits of an ieee754_u128. add, sub, mul and div also take
// precisions from 2 (FP8 E4M3 and E5M2), on datapaths widened to 5 bits of precision and
// folded back into the sticky bit (before, precisions below 5 shifted by negative amounts
// and gave wrong results); sqrt keeps the limits above (ieee754_sqrt_raw takes FP8).

#ifndef IEEE754_MODEL_H
#define IEEE754_MODEL_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef unsigned __int128 ieee754_u128;

// Returns 1 if the format is supported by every unit.
int ieee754_format_ok(int data_w, int exp_w);

// Rounding modes, encoded as the rnd_mode input of the units (RISC-V frm).
// Values 5 to 7 round to nearest, ties to even, as in the RTL.
enum {
  IEEE754_RNE = 0,  // to nearest, ties to even (default)
  IEEE754_RTZ = 1,  // toward zero
  IEEE754_RDN = 2,  // toward -infinity
  IEEE754_RUP = 3,  // toward +infinity
  IEEE754_RMM = 4   // to nearest, ties away from zero
};

// Encodings of the special values, for later operations and mac units created after the
// call. IEEE (default): infinities and NaNs as in IEEE 754. FN (OCP FP8 E4M3): no
// infinities; the largest exponent holds normal numbers and the only NaN has every
// exponent and fraction bit set. FINITE (OCP FP4 E2M1): no infinities and no NaN.
// Without infinities, overflow saturates to the largest finite number in every rounding
// mode; without NaN, an invalid operation also gives the largest finite number.
enum { IEEE754_SPECIAL_IEEE, IEEE754_SPECIAL_FN, IEEE754_SPECIAL_FINITE };
void ieee754_set_special(int kind);
// Subnormals of the fmac units created after the call and of ieee754_fma: 1 (default) as
// IEEE 754; 0 flushed, as fmac and ffma with SUBNORMALS 0 (subnormal operands are zeros,
// results below the normal range are zeros)
void ieee754_set_subnormals(int on);
int ieee754_get_subnormals(void);
int ieee754_get_special(void);
// The kind of the OCP formats, as the RTL's fmac takes it: FINITE below 8 bits (FP4 E2M1,
// FP6 E3M2), FN for FP8 E4M3, IEEE for the others
int ieee754_special_of(int data_w, int exp_w);

// IEEE 754 exception flags, in RISC-V fflags (and SoftFloat) order. Every operation ORs
// the exceptions it raises into a flag word, which ieee754_clear_flags clears. Underflow
// is a tiny and inexact result, tininess detected after rounding (RISC-V, x86). An fmac
// stream raises the overflow, underflow and inexact of its result only.
enum {
  IEEE754_NX = 1,   // inexact
  IEEE754_UF = 2,   // underflow
  IEEE754_OF = 4,   // overflow
  IEEE754_DZ = 8,   // divide by zero
  IEEE754_NV = 16   // invalid operation
};
unsigned ieee754_get_flags(void);
void ieee754_clear_flags(void);

// Sets the rounding mode of later add, sub, mul, div and fmac products (low 3 bits of mode).
void ieee754_set_rounding(int mode);
int ieee754_get_rounding(void);

// fadd, fmul and fdiv; fpu funct 0 to 3 is add, sub, mul and div.
uint64_t ieee754_add(uint64_t a, uint64_t b, int data_w, int exp_w);
uint64_t ieee754_sub(uint64_t a, uint64_t b, int data_w, int exp_w);
uint64_t ieee754_mul(uint64_t a, uint64_t b, int data_w, int exp_w);
uint64_t ieee754_div(uint64_t a, uint64_t b, int data_w, int exp_w);

// fdivsqrt's square root, correctly rounded; the root of a negative number is NaN (NV),
// that of -0 is -0.
uint64_t ieee754_sqrt(uint64_t a, int data_w, int exp_w);

// ffma: a*b + c, rounded once. Returns 0 for an unsupported format.
uint64_t ieee754_fma(uint64_t a, uint64_t b, uint64_t c, int data_w, int exp_w);
ieee754_u128 ieee754_fma_w(ieee754_u128 a, ieee754_u128 b, ieee754_u128 c, int data_w, int exp_w);

// fcvt: an int_w-bit integer (two's complement, or unsigned with is_unsigned) to a float,
// and a float to an integer, rounded in the current mode, as RISC-V fcvt: a float out of
// the integer's range gives NV and saturates, to the largest integer for a NaN or above,
// to the smallest below (0 unsigned). int_w <= 64. Returns 0 for an unsupported format.
uint64_t ieee754_from_int(uint64_t a, int is_unsigned, int int_w, int data_w, int exp_w);
uint64_t ieee754_to_int(uint64_t a, int is_unsigned, int int_w, int data_w, int exp_w);

// Conversions from and to binary64, always rounding to nearest even.
uint64_t ieee754_from_double(double value, int data_w, int exp_w);
double ieee754_to_double(uint64_t bits, int data_w, int exp_w);
ieee754_u128 ieee754_from_double_w(double value, int data_w, int exp_w);
double ieee754_to_double_w(ieee754_u128 bits, int data_w, int exp_w);

// Streaming fmac: a clocked model of the mac pipeline.
typedef struct ieee754_mac ieee754_mac;

// An unpacked operand, as the cores take it: special flags, the sign, the biased exponent
// (1 for zeros and subnormals) and the significand (the hidden bit included)
typedef struct {
  int nan;
  int snan;  // a signaling NaN: IEEE, the top fraction bit clear
  int inf;
  int zero;
  int sign;
  uint64_t exp;
  ieee754_u128 man;
} ieee754_unpacked;

// Returns NULL if the format is unsupported or the accumulator exceeds 256 bits
// (lguard_w + rguard_w + 2 * (data_w - exp_w) + 5 <= 256).
ieee754_mac *ieee754_mac_new(int data_w, int exp_w, int lguard_w, int rguard_w);
void ieee754_mac_free(ieee754_mac *mac);
// Ends a stream without its result: a new stream starts at the next push
void ieee754_mac_clear(ieee754_mac *mac);
// 1: the pipeline computed without its registers, for products pushed back to back as
// ieee754_mac_push does (the same results and statistics, several times faster; the
// stream's value read without a copy); 0 (default): clocked register by register as the RTL.
// Clears the stream.
void ieee754_mac_set_fast(ieee754_mac *mac, int fast);
// A copy of the unit and its stream so far: finishing the copy gives the sum of the products
// pushed until now, and the original stream goes on.
ieee754_mac *ieee754_mac_copy(const ieee754_mac *mac);

// Architecture studies only: the largest left shift of the accumulator normalization per
// accumulation. The RTL shifts by 1 (the default); a step of at least the accumulator width
// normalizes fully every cycle.
void ieee754_mac_set_step(ieee754_mac *mac, int step);

// Architecture studies only: how the accumulator drops its EXTRA low bits on feedback. The
// RTL rounds to nearest, ties to even (the default).
enum {
  IEEE754_FB_ODD,       // last kept bit |= OR of the dropped bits
  IEEE754_FB_TRUNC,     // truncate
  IEEE754_FB_FIRST,     // last kept bit |= first dropped bit
  IEEE754_FB_NEAR_UP,   // nearest, ties up
  IEEE754_FB_NEAR_EVEN  // nearest, ties to even
};
void ieee754_mac_set_feedback(ieee754_mac *mac, int fb);

// Architecture studies only: since the unit was created, the products accumulated, those
// aligned with an accumulator not yet fully normalized, and the sum of its missing
// normalization bits.
void ieee754_mac_stats(const ieee754_mac *mac, long *accs, long *lagged, long *lag_bits);

// SUBNORMALS 0, as the posit units' core and the AMD-like fmac: subnormal operands are
// zeros, operands are taken as normalized (no leading-zero shift) and sums below the
// normal range are flushed to zero. The default is 1 (IEEE 754), or the mode of
// ieee754_set_subnormals when the unit was created.
void ieee754_mac_set_subnormals(ieee754_mac *mac, int subnormals);
// The one-cycle loop (fmac_core1.v) or the pipelined core (fmac_core.v); the default is the
// one-cycle loop up to 16 bits, as in fmac.v.
void ieee754_mac_set_loop1(ieee754_mac *mac, int loop1);

// Applies one product of the current stream. The stream rounds in the mode current at
// its last product, as fmac samples rnd_mode with it.
void ieee754_mac_push(ieee754_mac *mac, uint64_t a, uint64_t b);

// Ends the stream and returns its sum; returns +0 for an empty stream.
uint64_t ieee754_mac_result(ieee754_mac *mac);

// push and result for any format, up to binary128
void ieee754_mac_push_w(ieee754_mac *mac, ieee754_u128 a, ieee754_u128 b);
// A product of unpacked operands (the RTL core's ports; another format's unpack straight in):
// the same as ieee754_mac_push_w of their encodings
void ieee754_mac_push_unpacked(ieee754_mac *mac, const ieee754_unpacked *a, const ieee754_unpacked *b);
ieee754_u128 ieee754_mac_result_w(ieee754_mac *mac);
// Ends the stream and returns the core's result before rounding: its sign, exponent
// (exp_w + 1 bits) and significand (precision + 3 bits, the last one sticky; one's complement
// when negative), as the core's res_sign, res_exp and res_man; the return value is the
// special flags {+0, -0, -inf, +inf, NaN} (bits 4 to 0), 0 for a number.
unsigned ieee754_mac_result_raw(ieee754_mac *mac, int *sign, uint64_t *exp, ieee754_u128 *man);

// Raw core operations: the result of Float's add, sub, mul, div, sqrt and ffma cores before
// rounding, for the formats whose units unpack their operands into a core of Float (posits,
// PT-Floats, takums) and round the result once with their own pack. Operands are raw
// encodings of the core format (data_w, exp_w) in the low data_w bits; the results have the
// convention of ieee754_mac_result_raw: the sign, the exponent (exp_w + 2 bits, two's
// complement, biased) and the significand (precision + 3 bits, the last one sticky; the two's
// complement of the magnitude when the sign is 1), whose leading one, at bit precision + 2,
// weighs 2^(exp - bias); the return value is the special flags {+0, -0, -inf, +inf, NaN}
// (bits 4 to 0), 0 for a number (a zero significand with flags 0: an exact cancellation,
// +0, or -0 rounding toward -infinity). The IEEE exceptions known before rounding (NV, DZ)
// are raised; ieee754_pack_raw raises the others. Formats: data_w <= 128, 2 <= exp_w <= 60,
// 2 <= data_w - exp_w <= 60 (ieee754_raw_format_ok); otherwise the result is NaN.
// ieee754_add(a, b) is ieee754_pack_raw of ieee754_add_raw(a, b), and so on.
int ieee754_raw_format_ok(int data_w, int exp_w);
unsigned ieee754_add_raw(ieee754_u128 a, ieee754_u128 b, int data_w, int exp_w, int *sign, uint64_t *exp,
                         ieee754_u128 *man);
unsigned ieee754_sub_raw(ieee754_u128 a, ieee754_u128 b, int data_w, int exp_w, int *sign, uint64_t *exp,
                         ieee754_u128 *man);
unsigned ieee754_mul_raw(ieee754_u128 a, ieee754_u128 b, int data_w, int exp_w, int *sign, uint64_t *exp,
                         ieee754_u128 *man);
unsigned ieee754_div_raw(ieee754_u128 a, ieee754_u128 b, int data_w, int exp_w, int *sign, uint64_t *exp,
                         ieee754_u128 *man);
unsigned ieee754_sqrt_raw(ieee754_u128 a, int data_w, int exp_w, int *sign, uint64_t *exp, ieee754_u128 *man);
// a*b + c, exact (ffma: the fmac stream a*b, c*1.0 with no guard bits)
unsigned ieee754_fma_raw(ieee754_u128 a, ieee754_u128 b, ieee754_u128 c, int data_w, int exp_w, int *sign,
                         uint64_t *exp, ieee754_u128 *man);
// Tests: 1 computes ieee754_fma_raw (and ieee754_fma) on the fmac model only, as the RTL's
// stream a*b, c*1.0; 0 (default) without the pipeline where it is the same (precisions 5 to 30)
void ieee754_fma_mac_only(int on);
// Rounds a raw result to the format (data_w, exp_w) in the current rounding mode, as the
// units' pack (the special values as ieee754_set_special set them)
ieee754_u128 ieee754_pack_raw(unsigned flags, int sign, uint64_t exp, ieee754_u128 man, int data_w, int exp_w);
// The raw sum of a stream so far, which goes on (ieee754_mac_result_raw of a copy)
unsigned ieee754_mac_peek_raw(const ieee754_mac *mac, int *sign, uint64_t *exp, ieee754_u128 *man);

#ifdef __cplusplus
}
#endif

#endif
