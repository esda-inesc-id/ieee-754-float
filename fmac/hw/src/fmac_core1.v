`timescale 1ns / 1ps

// fmac_core for small formats: the product, its alignment and the addition in one clock
// cycle into a single accumulator, without pipeline registers. At the end of a stream (the
// first cycle with valid_i low) the outputs carry the normalized accumulator, which pack
// rounds and registers. The arithmetic is that of fmac_core with STEP = 1.
module fmac_core1 #(
   parameter EXP_W      = 2,
   parameter MAN_W      = 2,
   parameter LGUARD_W   = 0,
   parameter RGUARD_W   = 0,
   // 1: IEEE 754 with subnormals. 0: the operands are normalized or zero, and results below
   // the normal range are flushed to zero (as in fmac_core). IEEE 754 only (FORMAT 0)
   parameter SUBNORMALS = 1,
   // the number format of the wrapper: 0 IEEE 754; 1 posit, 2 PT-Float (FORMAT_* below), each
   // with one unsigned zero and one (quiet) NaN: the infinity and signaling-NaN inputs are
   // unused, without logic, and no result is infinite. Their wrappers size EXP_W so that
   // every operand and product exponent (and ffma's result) is a normal exponent: no logic
   // for products out of that range
   parameter FORMAT = 0,
   // test only, not for designs (FORMAT 2): each stream's sum starts at 1 * 2**(3 * 2**(EXP_W-1))
   // (1), above every normal exponent, or at -1 * 2**0 (2), below every product, for tests
   // of sums far above or below the products, which real streams reach only after
   // billions of products or not at all; 0 (default) none
   parameter PRELOAD = 0
) (
   input clk,
   input rst,

   input  valid_i,
   output valid_o,

   input             op_a_sign,
   input [EXP_W-1:0] op_a_exp,
   input [MAN_W-1:0] op_a_man,
   input             op_a_nan,
   input             op_a_inf,
   input             op_a_zero,

   input             op_b_sign,
   input [EXP_W-1:0] op_b_exp,
   input [MAN_W-1:0] op_b_man,
   input             op_b_nan,
   input             op_b_inf,
   input             op_b_zero,

   // special result code {kind, sign}, as in pack
   output [2:0] res_special,

   output               res_sign,
   // never negative and below 2**(EXP_W+1)
   output [    EXP_W:0] res_exp,
   output [MAN_W+3-1:0] res_man
);

   localparam FORMAT_IEEE = 0, FORMAT_POSIT = 1, FORMAT_PTFLOAT = 2;
   localparam IEEE = FORMAT == FORMAT_IEEE;

   localparam EXTRA = 3;
   localparam [EXP_W:0] BIAS = {2'b0, {(EXP_W - 1) {1'b1}}};
   // exponent of an empty accumulator or zero product: below any real product
   localparam ACC_W = LGUARD_W + 1 + 2 * MAN_W + RGUARD_W;
   // Accumulator exponent: signed, two bits wider than the format's, and wider still for
   // exponents under 5 bits, so that it holds the sum of at least 2**16 products of the
   // largest magnitude (its range above the largest product is 2**(XE+EXP_W-1))
   localparam XE = EXP_W < 5 ? 5 - EXP_W : 0;
   localparam AE_W = EXP_W + 2 + XE;
   localparam [AE_W-1:0] EXP_ZERO = -({2'b01, {EXP_W{1'b0}}} + 2 * MAN_W);
   // the start of a stream's sum: zero (EXP_ZERO), or with PRELOAD (above)
   localparam PRE = PRELOAD != 0 && FORMAT == FORMAT_PTFLOAT;
   localparam [AE_W-1:0] CLR_EXP = !PRE ? EXP_ZERO : PRELOAD == 2 ? 0 : {2'b11, {(EXP_W - 1) {1'b0}}};
   localparam [ACC_W+1:0] CLR_MAN = !PRE ? {(ACC_W + 2) {1'b0}} :
      {PRELOAD == 2 ? 4'b1111 : 4'b0001, {(ACC_W - 2) {1'b0}}};
   localparam SUB = IEEE && SUBNORMALS;
   // a product's exponent: in IEEE 754 that of the accumulator, for products out of the
   // normal range and EXP_ZERO; in other formats a normal exponent, zero products flagged
   localparam ME_W = IEEE ? AE_W : EXP_W;

   reg                  valid_d1;
   reg  [   AE_W-1:0]   acc_exp_reg;
   reg  [ACC_W+EXTRA:0] acc_man_reg;

   // Exact product of the normalized significands, in two's complement
   wire [MAN_W-1:0] a_man, b_man;
   wire [ME_W-1:0] mul_exp_n;
   localparam LZ_W = $clog2(MAN_W + 1);
   generate
      if (SUB) begin : gen_sub_in
         wire [LZ_W-1:0] a_lz, b_lz;
         cls #(
            .DATA_W(MAN_W)
         ) cls_a (
            .data_in (op_a_man),
            .data_out(a_lz)
         );
         cls #(
            .DATA_W(MAN_W)
         ) cls_b (
            .data_in (op_b_man),
            .data_out(b_lz)
         );
         assign a_man = op_a_man << a_lz;
         assign b_man = op_b_man << b_lz;
         assign mul_exp_n = {{(AE_W - EXP_W) {1'b0}}, op_a_exp} +
            {{(AE_W - EXP_W) {1'b0}}, op_b_exp} - BIAS - a_lz - b_lz;
      end else begin : gen_norm_in
         assign a_man = op_a_man;
         assign b_man = op_b_man;
         if (IEEE) begin : gen_ieee_exp
            assign mul_exp_n = {{(AE_W - EXP_W) {1'b0}}, op_a_exp} +
               {{(AE_W - EXP_W) {1'b0}}, op_b_exp} - BIAS;
         end else begin : gen_fmt_exp
            assign mul_exp_n = op_a_exp + op_b_exp - BIAS[EXP_W-1:0];
         end
      end
   endgenerate

   wire mul_sign = op_a_sign ^ op_b_sign;
   wire mul_zero = ~(|a_man & |b_man);
   // a zero product must not take part in the alignment: in IEEE 754 it takes EXP_ZERO, in
   // other formats it is the smaller addend, whatever its exponent
   wire [ME_W-1:0] mul_exp;
   wire comp;
   wire [2*MAN_W-1:0] mul_man = a_man * b_man;
   wire [2*MAN_W-1:0] mul_man_c_ = mul_man ^ {(2 * MAN_W) {mul_sign}};
   wire [ACC_W+EXTRA:0] mul_man_c = {
      {(LGUARD_W + 2) {mul_sign}}, mul_man_c_, {(RGUARD_W + EXTRA) {mul_sign}}
   };

   // Feedback: the accumulator rounded to nearest, ties to even, dropping the EXTRA low
   // bits, then shifted by one bit right or left, or cleared by the first product
   wire acc_rnd = acc_man_reg[EXTRA-1] & (acc_man_reg[EXTRA] | (|acc_man_reg[EXTRA-2:0]));
   wire [ACC_W:0] acc_fb = acc_man_reg[ACC_W+EXTRA:EXTRA] + {{ACC_W{1'b0}}, acc_rnd};
   wire ovf = ^acc_man_reg[ACC_W+EXTRA-:2];
   // the two bits below the sign are equal, and the accumulator is not zero; undf matters
   // only without ovf, when the sign equals the bit below it, so in the nonzero test the
   // sign stands for both bits
   wire undf = (~^acc_man_reg[ACC_W+EXTRA-1-:2]) &
      (|{acc_man_reg[ACC_W+EXTRA], acc_man_reg[ACC_W+EXTRA-3:0]});
   wire [AE_W-1:0] fb_exp = ~valid_d1 ? CLR_EXP :
      ovf ? acc_exp_reg + 1'b1 :
      undf ? acc_exp_reg - 1'b1 :
      acc_exp_reg;
   wire [ACC_W+1:0] fb_man_hi =
      ~valid_d1 ? CLR_MAN :
      ovf ? {acc_man_reg[ACC_W+EXTRA], acc_fb} :
      undf ? {acc_fb[ACC_W-1:0], 2'b00} :
      {acc_fb, 1'b0};

   // Alignment of the smaller addend, with a sticky bit
   wire [AE_W-1:0] big_exp;
   wire [ME_W-1:0] small_exp;
   generate
      if (IEEE) begin : gen_ieee_comp
         assign mul_exp = mul_zero ? EXP_ZERO : mul_exp_n;
         assign comp = $signed(mul_exp) >= $signed(fb_exp);  // exponents can be negative
         assign big_exp = comp ? mul_exp : fb_exp;
         assign small_exp = comp ? fb_exp : mul_exp;
      end else begin : gen_fmt_comp
         assign mul_exp = mul_exp_n;
         assign comp = ~mul_zero & ($signed({{(AE_W - EXP_W) {1'b0}}, mul_exp}) >= $signed(fb_exp));
         assign big_exp = comp ? {{(AE_W - EXP_W) {1'b0}}, mul_exp} : fb_exp;
         // below a product, the accumulator's exponent is a normal one (EXP_ZERO only for an
         // empty accumulator, whose significand is 0)
         assign small_exp = comp ? fb_exp[EXP_W-1:0] : mul_exp;
      end
   endgenerate
   wire [ACC_W+EXTRA:0] big_man = comp ? mul_man_c : {fb_man_hi, {(EXTRA - 1) {1'b0}}};
   // a negative product that is the smaller addend is aligned as a magnitude and negated
   // after the shift (sticky included), so the carry-in completes its two's complement
   // (the smaller addend has EXTRA - 1 low zero bits, which are not shifted)
   wire [ACC_W+1:0] small_man = comp ? fb_man_hi :
      {{(LGUARD_W + 2) {1'b0}}, mul_man, {(RGUARD_W + 1) {1'b0}}};
   wire inv = ~comp & mul_sign;

   // from a shift of ACC_W + EXTRA on, every bit of the smaller addend is below the adder's
   // EXTRA - 1 low bits, and only its sign is above them
   localparam SH_LIM = ACC_W + EXTRA;
   localparam SH_W = $clog2(SH_LIM + 1);
   wire [AE_W-1:0] diff_exp = big_exp - small_exp;
   wire [SH_W-1:0] shift = (diff_exp > SH_LIM) ? SH_LIM[SH_W-1:0] : diff_exp[SH_W-1:0];
   // the bits shifted below the adder's EXTRA - 1 low bits make the sticky bit
   wire [ACC_W+EXTRA:0] small_al;
   generate
      if (IEEE && BIAS + MAN_W > EXTRA + 1) begin : gen_sticky_shift
         // the whole addend shifted, the bits below the cut ORed (cheaper than a mask)
         wire [ACC_W+1+SH_LIM:0] small_in = $signed({small_man, {SH_LIM{1'b0}}}) >>> shift;
         assign small_al = {small_in[ACC_W+1+SH_LIM-:ACC_W+EXTRA], |small_in[ACC_W+1:0]};
      end else begin : gen_sticky_mask
         // other formats, and IEEE 754 formats whose sums are multiples of a quarter of the
         // smallest subnormal (BIAS + MAN_W <= EXTRA + 1, FP4), leave the low bits of a whole
         // shifted word never set (their products' low zeros, narrow exponent spans, coarse
         // sums): only the kept bits are shifted, and the sticky bit is small_man's bits j
         // with j + EXTRA - 2 < shift, from a mask
         wire [ACC_W+EXTRA-1:0] small_sh = $signed({small_man, {(EXTRA - 2) {1'b0}}}) >>> shift;
         wire [ACC_W+EXTRA-1:0] keep = {(ACC_W + EXTRA) {1'b1}} << shift;
         assign small_al = {small_sh, |(small_man & ~keep[ACC_W+EXTRA-1:EXTRA-2])};
      end
   endgenerate

   // Accumulation; the +1 of a negative product's two's complement is the carry-in
   wire [ACC_W+EXTRA:0] acc_man = big_man + (small_al ^ {(ACC_W + EXTRA + 1) {inv}}) +
      {{(ACC_W + EXTRA) {1'b0}}, mul_sign};

   always @(posedge clk, posedge rst) begin
      if (rst) begin
         acc_exp_reg <= {AE_W{1'b0}};
         acc_man_reg <= {(ACC_W + 1 + EXTRA) {1'b0}};
         valid_d1    <= 1'b0;
      end else begin
         if (valid_i) begin
            acc_exp_reg <= big_exp;
            acc_man_reg <= acc_man;
         end
         valid_d1 <= valid_i;
      end
   end

   // Special cases over the stream
   // {+0, -0, -inf, +inf, NaN}; in other formats {+0, -0, NaN}
   localparam FL_W = IEEE ? 5 : 3;
   wire term_nan;
   wire term_sign = op_a_sign ^ op_b_sign;
   wire term_zero = (op_a_zero | op_b_zero) & ~term_nan;
   wire [FL_W-1:0] term_flags;
   generate
      if (!IEEE) begin : gen_no_specials_term
         assign term_nan = op_a_nan | op_b_nan;
         assign term_flags = {term_zero & ~term_sign, term_zero & term_sign, term_nan};
      end else begin : gen_ieee_term
         assign term_nan = op_a_nan | op_b_nan | (op_a_inf & op_b_zero) | (op_a_zero & op_b_inf);
         wire term_inf = (op_a_inf | op_b_inf) & ~term_nan;
         assign term_flags = {
            term_zero & ~term_sign, term_zero & term_sign, term_inf & term_sign,
            term_inf & ~term_sign, term_nan
         };
      end
   endgenerate

   reg  [FL_W-1:0] acc_flags;
   wire [FL_W-1:0] acc_merge = {
      acc_flags[FL_W-1-:2] & term_flags[FL_W-1-:2], acc_flags[FL_W-3:0] | term_flags[FL_W-3:0]
   };
   always @(posedge clk, posedge rst) begin
      if (rst) begin
         acc_flags <= {FL_W{1'b0}};
      end else if (valid_i) begin
         // NaN and infinities are sticky; a signed zero needs every term to be a zero of
         // that sign, so the result keeps that sign in every rounding mode
         acc_flags <= valid_d1 ? acc_merge : term_flags;
      end
   end

   generate
      if (!IEEE) begin : gen_no_specials_special
         // a NaN, or -0 or +0 for zeros of one sign
         wire special = |acc_flags;
         assign res_special = {~special ? 2'b00 : acc_flags[0] ? 2'b01 : 2'b11, acc_flags[1]};
      end else begin : gen_ieee_special
         wire res_nan = acc_flags[0] | (acc_flags[1] & acc_flags[2]);
         wire special = |acc_flags;
         // a NaN, -0 or +0 for streams of signed zeros, or an infinity
         wire res_zero = acc_flags[3] | acc_flags[4];
         assign res_special = {
            ~special ? 2'b00 : res_nan ? 2'b01 : res_zero ? 2'b11 : 2'b10,
            acc_flags[3] | (~acc_flags[4] & acc_flags[2])
         };
      end
   endgenerate

   // End of a stream: the normalized accumulator
   assign valid_o  = valid_d1 & ~valid_i;
   assign res_sign = acc_man_reg[ACC_W+EXTRA];

   // exponent at which the normalized result has the subnormal exponent (1)
   localparam [AE_W-1:0] EXP_MIN = -(LGUARD_W + 2);
   localparam RSHIFT_LIM = MAN_W + 2;
   localparam RSH_W = $clog2(RSHIFT_LIM + 1);
   localparam LSC_W = $clog2(ACC_W + EXTRA + 1);
   localparam OFFSET = LGUARD_W + 4;  // the top accumulator bit has weight 2**(OFFSET-1)

   // the leading sign bits of the accumulator are the leading zeros of its XOR with the sign;
   // the top bit of the XOR is always 0, so cls counts the bits below it: the leading sign
   // bits are lsc + 1, and the shifts and exponents below take that 1 as a constant
   wire [LSC_W-1:0] lsc;
   cls #(
      .DATA_W(ACC_W + EXTRA)
   ) cls0 (
      .data_in (acc_man_reg[ACC_W+EXTRA-1:0] ^ {(ACC_W + EXTRA) {res_sign}}),
      .data_out(lsc)
   );

   wire [AE_W-1:0] exp_diff = EXP_MIN[AE_W-1:0] + 1'b1 - acc_exp_reg + lsc;

   // the result's exponent, from the left shift less 1, never negative; with a wider
   // accumulator exponent (XE > 0), from 2**(EXP_W+1)-1 up it saturates at 2**(EXP_W+1)-2,
   // an overflow for pack that a rounding carry cannot wrap
   wire [AE_W-1:0] res_e;
   wire [EXP_W:0] res_exp_s;
   generate
      if (XE > 0) begin : gen_exp_sat
         assign res_exp_s = (res_e[AE_W-1:EXP_W+1] != 0 || &res_e[EXP_W:0]) ?
            {{EXP_W{1'b1}}, 1'b0} : res_e[EXP_W:0];
      end else begin : gen_exp
         assign res_exp_s = res_e[EXP_W:0];
      end

      if (SUB) begin : gen_sub_out
         wire [AE_W-1:0] exp_diff2 = EXP_MIN[AE_W-1:0] - acc_exp_reg;
         wire [AE_W-1:0] exp_diff2_1 = acc_exp_reg - EXP_MIN[AE_W-1:0] - 1'b1;
         // the left shift less 1
         wire [AE_W-1:0] lshift = exp_diff[AE_W-1] ? lsc : exp_diff2_1;

         // right shift of a result below the subnormal exponent; the accumulator's exponent
         // is that low in the small formats only for a zero sum, so the shift is not a named
         // wire
         wire [ACC_W+EXTRA+RSHIFT_LIM:0] man_rsht = $signed({acc_man_reg, {RSHIFT_LIM{1'b0}}}) >>>
            ((exp_diff2 > RSHIFT_LIM) ? RSHIFT_LIM[RSH_W-1:0] : exp_diff2[RSH_W-1:0]);
         // the normalized accumulator above its last bit, which is 0 when shifted left and the
         // sticky bit of the right shift otherwise
         wire [ACC_W+EXTRA:1] man_norm = exp_diff2[AE_W-1] ?
            acc_man_reg[ACC_W+EXTRA-1:0] << lshift : man_rsht[ACC_W+EXTRA+RSHIFT_LIM:RSHIFT_LIM+1];

         assign res_e   = acc_exp_reg - lshift + (OFFSET - 2);
         assign res_exp = res_exp_s;
         // A sum is a multiple of the smallest product, the smallest subnormal squared, so a
         // subnormal sum has no bit below its round bit when that is at least the round bit's
         // weight, the smallest subnormal over 2**(EXTRA-1) (BIAS + MAN_W <= EXTRA + 1, as
         // FP4 E2M1): no sticky bit of the right shift then
         if (BIAS + MAN_W > EXTRA + 1) begin : gen_rsht_sticky
            assign res_man = {
               man_norm[ACC_W+EXTRA-:MAN_W+EXTRA-1],
               |{man_norm[ACC_W+EXTRA-(MAN_W+EXTRA-1):1], ~exp_diff2[AE_W-1] & (|man_rsht[RSHIFT_LIM:0])}
            };
         end else begin : gen_no_rsht_sticky
            assign res_man = {
               man_norm[ACC_W+EXTRA-:MAN_W+EXTRA-1], |man_norm[ACC_W+EXTRA-(MAN_W+EXTRA-1):1]
            };
         end
      end else begin : gen_flush_out
         // full normalization; below the normal range (exp_diff > 0) the result is zero
         wire tiny = ~exp_diff[AE_W-1] & (exp_diff != 0);
         // the normalized accumulator without its sign bit
         wire [ACC_W+EXTRA-1:0] man_norm = acc_man_reg[ACC_W+EXTRA-1:0] << lsc;

         assign res_e = acc_exp_reg - lsc + (OFFSET - 2);
         assign res_exp = tiny ? {(EXP_W + 1) {1'b0}} : res_exp_s;
         assign res_man = tiny ? {(MAN_W + EXTRA) {1'b0}} : {
            man_norm[ACC_W+EXTRA-1-:MAN_W+EXTRA-1], |man_norm[ACC_W+EXTRA-1-(MAN_W+EXTRA-1):0]
         };
      end
   endgenerate

endmodule
