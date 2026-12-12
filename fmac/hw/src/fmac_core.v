`timescale 1ns / 1ps

module fmac_core #(
   parameter EXP_W      = 8,
   parameter MAN_W      = 24,
   parameter LGUARD_W   = 0,
   parameter RGUARD_W   = 0,
   // largest left normalization shift of the accumulator per accumulation: 1, or up to
   // LGUARD_W + 2 * MAN_W + RGUARD_W + 3 for full normalization (architecture studies)
   parameter STEP       = 1,
   // 1: IEEE 754 with subnormals. 0: the operands are normalized or zero, and results below
   // the normal range are flushed to zero (posit, whose results never are; IEEE 754 with
   // flush to zero): no operand normalization and no right shift of the result. IEEE 754
   // only (FORMAT 0)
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

   input      valid_i,
   output reg valid_o,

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
   output [       2:0] res_special,

   output reg               res_sign,
   // never negative and below 2**(EXP_W+1)
   output reg [    EXP_W:0] res_exp,
   output reg [MAN_W+3-1:0] res_man
);

   localparam FORMAT_IEEE = 0, FORMAT_POSIT = 1, FORMAT_PTFLOAT = 2;
   localparam IEEE = FORMAT == FORMAT_IEEE;

   localparam EXTRA = 3;

   localparam [EXP_W:0] BIAS = {2'b0, {(EXP_W - 1) {1'b1}}};

   // exponent of an empty accumulator or zero product: below any real product
   localparam [EXP_W+1:0] EXP_ZERO = -({2'b01, {EXP_W{1'b0}}} + 2 * MAN_W);
   localparam SUB = IEEE && SUBNORMALS;
   // a product's exponent: in IEEE 754 that of the accumulator, for products out of the
   // normal range and EXP_ZERO; in other formats a normal exponent, zero products flagged
   localparam ME_W = IEEE ? EXP_W + 2 : EXP_W;

   // pipeline stage 1
   reg             A_sign_reg;
   reg [EXP_W-1:0] A_Exponent_reg;
   reg [MAN_W-1:0] A_Mantissa_reg;

   reg             B_sign_reg;
   reg [EXP_W-1:0] B_Exponent_reg;
   reg [MAN_W-1:0] B_Mantissa_reg;

   // the significands, normalized with subnormals so that subnormal products keep full
   // precision, and the exponent of their product
   wire [MAN_W-1:0] A_man_n, B_man_n;
   wire [ME_W-1:0] mul_exp_n;
   localparam LZ_W = $clog2(MAN_W + 1);
   generate
      if (SUB) begin : gen_sub_in
         wire [LZ_W-1:0] A_lz, B_lz;
         cls #(
            .DATA_W(MAN_W)
         ) cls_a (
            .data_in (op_a_man),
            .data_out(A_lz)
         );
         cls #(
            .DATA_W(MAN_W)
         ) cls_b (
            .data_in (op_b_man),
            .data_out(B_lz)
         );
         reg [LZ_W-1:0] A_lz_reg, B_lz_reg;
         always @(posedge clk, posedge rst) begin
            if (rst) begin
               A_lz_reg <= {LZ_W{1'b0}};
               B_lz_reg <= {LZ_W{1'b0}};
            end else begin
               A_lz_reg <= A_lz;
               B_lz_reg <= B_lz;
            end
         end
         assign A_man_n = op_a_man << A_lz;
         assign B_man_n = op_b_man << B_lz;
         assign mul_exp_n = {2'd0, A_Exponent_reg} + {2'd0, B_Exponent_reg} - BIAS - A_lz_reg - B_lz_reg;
      end else begin : gen_norm_in
         assign A_man_n = op_a_man;
         assign B_man_n = op_b_man;
         if (IEEE) begin : gen_ieee_exp
            assign mul_exp_n = {2'd0, A_Exponent_reg} + {2'd0, B_Exponent_reg} - BIAS;
         end else begin : gen_fmt_exp
            assign mul_exp_n = A_Exponent_reg + B_Exponent_reg - BIAS[EXP_W-1:0];
         end
      end
   endgenerate

   reg             valid_d1;
   always @(posedge clk, posedge rst) begin
      if (rst) begin
         A_sign_reg     <= 1'b0;
         A_Exponent_reg <= {EXP_W{1'b0}};
         A_Mantissa_reg <= {MAN_W{1'b0}};

         B_sign_reg     <= 1'b0;
         B_Exponent_reg <= {EXP_W{1'b0}};
         B_Mantissa_reg <= {MAN_W{1'b0}};

         valid_d1       <= 1'b0;
      end else begin
         A_sign_reg     <= op_a_sign;
         A_Exponent_reg <= op_a_exp;
         A_Mantissa_reg <= A_man_n;

         B_sign_reg     <= op_b_sign;
         B_Exponent_reg <= op_b_exp;
         B_Mantissa_reg <= B_man_n;

         valid_d1       <= valid_i;
      end
   end

   // Multiplication
   wire mul_sign = A_sign_reg ^ B_sign_reg;
   wire mul_zero = ~(|A_Mantissa_reg & |B_Mantissa_reg);
   // a zero product must not take part in the alignment: in IEEE 754 it takes EXP_ZERO, in
   // other formats it is the smaller addend, whatever its exponent
   wire [ME_W-1:0] mul_exp;
   wire [2*MAN_W-1:0] mul_man = A_Mantissa_reg * B_Mantissa_reg;

   // pipeline stage 2
   reg mul_sign_reg;
   reg [ME_W-1:0] mul_exp_reg;
   reg [2*MAN_W-1:0] mul_man_reg;

   reg valid_d2;
   always @(posedge clk, posedge rst) begin
      if (rst) begin
         mul_sign_reg <= 1'b0;
         mul_exp_reg  <= {ME_W{1'b0}};
         mul_man_reg  <= {(2 * MAN_W) {1'b0}};

         valid_d2     <= 1'b0;
      end else begin
         mul_sign_reg <= mul_sign;
         mul_exp_reg  <= mul_exp;
         mul_man_reg  <= mul_man;

         valid_d2     <= valid_d1;
      end
   end

   localparam ACC_W = LGUARD_W + 1 + 2 * MAN_W + RGUARD_W;
   // PRELOAD (above): the first accumulator of a stream starts there instead of at zero (the
   // other one, which joins it at the end of the stream, starts at zero)
   localparam PRE = PRELOAD != 0 && FORMAT == FORMAT_PTFLOAT;
   localparam [EXP_W+1:0] PRE_EXP = PRELOAD == 2 ? 0 : {2'b11, {(EXP_W - 1) {1'b0}}};
   localparam [ACC_W+1:0] PRE_MAN = {PRELOAD == 2 ? 4'b1111 : 4'b0001, {(ACC_W - 2) {1'b0}}};

   // Accumulation in 2's Complement
   wire [2*MAN_W-1:0] mul_man_c_ = mul_man_reg ^ {(2 * MAN_W) {mul_sign_reg}};
   wire [ACC_W+EXTRA:0] mul_man_c = {
      {(LGUARD_W + 2) {mul_sign_reg}}, mul_man_c_, {(RGUARD_W + EXTRA) {mul_sign_reg}}
   };

   reg [EXP_W+1:0] acc_exp_reg, acc_exp_reg2;
   reg [ACC_W+EXTRA:0] acc_man_reg;
   // the other accumulator, as fed back: whole (with its low bits and sticky bit) in the drain
   reg [ACC_W+EXTRA:0] acc_man_reg2;

   // Feedback rounded to nearest, ties to even, dropping the EXTRA low bits
   wire acc_rnd = acc_man_reg[EXTRA-1] & (acc_man_reg[EXTRA] | (|acc_man_reg[EXTRA-2:0]));
   wire [ACC_W:0] acc_fb = acc_man_reg[ACC_W+EXTRA:EXTRA] + {{ACC_W{1'b0}}, acc_rnd};

   wire [EXP_W+1:0] A_exp_int = valid_d2 ? mul_exp_reg : acc_exp_reg2;
   wire [ACC_W+EXTRA:0] A_man_int = valid_d2 ? mul_man_c : acc_man_reg2;
   // a negative product that is the smaller addend is aligned as a magnitude and negated
   // after the shift (sticky included), so the carry-in completes its two's complement
   // (the smaller addend has EXTRA - 1 low zero bits, which are not stored)
   wire [ACC_W+EXTRA:0] A_man_pos = valid_d2 ?
      {{(LGUARD_W + 2) {1'b0}}, mul_man_reg, {(RGUARD_W + EXTRA) {1'b0}}} : acc_man_reg2;

   wire cin_int = valid_d2 & mul_sign_reg;

   // The first two products of a stream start the even and odd accumulators from zero
   reg valid_d3, valid_d4;
   wire acc_clr = (valid_d2 & ~valid_d3) | (valid_d3 & ~valid_d4);

   wire ovf_int = ^acc_man_reg[ACC_W+EXTRA-:2];
   wire undf_int = (~^acc_man_reg[ACC_W+EXTRA-1-:2]) & (|acc_man_reg);

   // left normalization: 1 bit, or up to STEP bits keeping two sign bits
   localparam STEP_LZ_W = $clog2(STEP + 2);
   wire [EXP_W+1:0] acc_exp_lsh;
   wire [ACC_W+1:0] B_man_c;
   // the drain (no product follows, ~valid_d2): the accumulator whole, not rounded, so the two
   // accumulators are added with their low bits and sticky bits and the stream is rounded once,
   // by pack; a right shift ORs the bit it drops into the sticky bit
   wire [ACC_W+EXTRA:0] acc_un;
   generate
      if (STEP == 1) begin : gen_step1
         assign acc_exp_lsh = acc_exp_reg - 1'b1;
         assign acc_un =
            acc_clr ? {(ACC_W + EXTRA + 1) {1'b0}} :
            ovf_int ? {acc_man_reg[ACC_W+EXTRA], acc_man_reg[ACC_W+EXTRA:2], |acc_man_reg[1:0]} :
            undf_int ? {acc_man_reg[ACC_W+EXTRA-1:0], 1'b0} :
            acc_man_reg;
         assign B_man_c =
            acc_clr ? {(ACC_W + 2) {1'b0}} :
            ovf_int ? {acc_man_reg[ACC_W+EXTRA], acc_fb} :
            undf_int ? {acc_fb[ACC_W-1:0], 2'b00} :
            {acc_fb, 1'b0};
      end else begin : gen_step
         // leading bits equal to the sign below it, within STEP + 1 bits
         wire [STEP_LZ_W-1:0] step_lz;
         cls #(
            .DATA_W(STEP + 1)
         ) cls_step (
            .data_in (acc_man_reg[ACC_W+EXTRA-1-:STEP+1] ^ {(STEP + 1) {acc_man_reg[ACC_W+EXTRA]}}),
            .data_out(step_lz)
         );
         wire [STEP_LZ_W-1:0] step_sh = step_lz - 1'b1;
         assign acc_exp_lsh = acc_exp_reg - step_sh;
         assign acc_un =
            acc_clr ? {(ACC_W + EXTRA + 1) {1'b0}} :
            ovf_int ? {acc_man_reg[ACC_W+EXTRA], acc_man_reg[ACC_W+EXTRA:2], |acc_man_reg[1:0]} :
            undf_int ? acc_man_reg << step_sh :
            acc_man_reg;
         assign B_man_c =
            acc_clr ? {(ACC_W + 2) {1'b0}} :
            ovf_int ? {acc_man_reg[ACC_W+EXTRA], acc_fb} :
            undf_int ? {acc_fb, 1'b0} << step_sh :
            {acc_fb, 1'b0};
      end
   endgenerate

   wire [EXP_W+1:0] B_exp_c = acc_clr ? EXP_ZERO :
      ovf_int ? acc_exp_reg + 1'b1 :
      undf_int ? acc_exp_lsh :
      acc_exp_reg;
   wire [EXP_W+1:0] B_exp_int;
   wire [ACC_W+1:0] B_man_hi;
   wire [ACC_W+EXTRA:0] B_full;
   generate
      if (PRE) begin : gen_preload
         wire first = valid_d2 & ~valid_d3;
         assign B_exp_int = first ? PRE_EXP : B_exp_c;
         assign B_man_hi = first ? PRE_MAN : B_man_c;
      end else begin : gen_no_preload
         assign B_exp_int = B_exp_c;
         assign B_man_hi = B_man_c;
      end
   endgenerate
   assign B_full = valid_d2 ? {B_man_hi, {(EXTRA - 1) {1'b0}}} : acc_un;

   wire comp;
   generate
      if (IEEE) begin : gen_ieee_comp
         assign mul_exp = mul_zero ? EXP_ZERO : mul_exp_n;
         assign comp = $signed(A_exp_int) >= $signed(B_exp_int);  // exponents can be negative
      end else begin : gen_fmt_comp
         assign mul_exp = mul_exp_n;
         reg mul_zero_reg;
         always @(posedge clk, posedge rst) begin
            if (rst) mul_zero_reg <= 1'b0;
            else mul_zero_reg <= mul_zero;
         end
         assign comp = ~(valid_d2 & mul_zero_reg) & ($signed(A_exp_int) >= $signed(B_exp_int));
      end
   endgenerate

   wire [EXP_W+1:0] A_exp = comp ? A_exp_int : B_exp_int;
   wire [ACC_W+EXTRA:0] A_man = comp ? A_man_int : B_full;

   wire [EXP_W+1:0] B_exp = comp ? B_exp_int : A_exp_int;
   wire [ACC_W+EXTRA:0] B_man = comp ? B_full : A_man_pos;
   wire inv_int = ~comp & cin_int;

   // from a shift of ACC_W + EXTRA on, every bit of the smaller addend is below the adder's
   // EXTRA - 1 low bits, and only its sign is above them
   localparam SH_LIM = ACC_W + EXTRA;

   // Align significants
   wire [EXP_W+1:0] diff_exp = A_exp - B_exp;
   localparam SH_W = $clog2(SH_LIM + 1);
   wire [SH_W-1:0] shift = (diff_exp > SH_LIM) ? SH_LIM[SH_W-1:0] : diff_exp[SH_W-1:0];
   // the bits shifted below the adder's EXTRA - 1 low bits make the sticky bit
   wire [ACC_W+EXTRA:0] B_al;
   generate
      if (IEEE) begin : gen_sticky_shift
         // the whole addend shifted, the bits below the cut ORed (cheaper than a mask)
         wire [ACC_W+EXTRA+SH_LIM:0] B_man_in = $signed({B_man, {SH_LIM{1'b0}}}) >>> shift;
         assign B_al = {B_man_in[ACC_W+EXTRA+SH_LIM-:ACC_W+EXTRA], |B_man_in[SH_LIM:0]};
      end else begin : gen_sticky_mask
         // other formats leave the low bits of a whole shifted word never set (their products'
         // low zeros and narrow exponent spans): only the kept bits are shifted, and the sticky
         // bit is B_man's bits j with j + EXTRA - 2 < shift, from a mask
         wire [ACC_W+EXTRA-1:0] B_man_sh = $signed(B_man[ACC_W+EXTRA:1]) >>> shift;
         wire [ACC_W+EXTRA-1:0] keep = {(ACC_W + EXTRA) {1'b1}} << shift;
         assign B_al = {B_man_sh, |(B_man[ACC_W+EXTRA:1] & ~keep) | B_man[0]};
      end
   endgenerate

   // pipeline stage 3
   reg [EXP_W+1:0] A_exp_reg;
   reg [ACC_W+EXTRA:0] A_man_reg;

   reg [ACC_W+EXTRA:0] B_man_reg;

   reg cin, inv;
   always @(posedge clk, posedge rst) begin
      if (rst) begin
         A_exp_reg <= {(EXP_W + 2) {1'b0}};
         A_man_reg <= {(ACC_W + 1 + EXTRA) {1'b0}};

         B_man_reg <= {(ACC_W + 1 + EXTRA) {1'b0}};

         cin       <= 1'b0;
         inv       <= 1'b0;

         valid_d3  <= 1'b0;
      end else begin
         A_exp_reg <= A_exp;
         A_man_reg <= A_man;

         B_man_reg <= B_al;

         cin       <= cin_int;
         inv       <= inv_int;

         valid_d3  <= valid_d2;
      end
   end

   // Accumulation
   wire [ACC_W+EXTRA:0] acc_man = A_man_reg + (B_man_reg ^ {(ACC_W + EXTRA + 1) {inv}}) + cin;

   // pipeline stage 4
   always @(posedge clk, posedge rst) begin
      if (rst) begin
         acc_exp_reg <= {(EXP_W + 2) {1'b0}};
         acc_man_reg <= {(ACC_W + 1 + EXTRA) {1'b0}};

         valid_d4    <= 1'b0;
      end else begin
         acc_exp_reg <= A_exp_reg;
         acc_man_reg <= acc_man;

         valid_d4    <= valid_d3;
      end
   end

   always @(posedge clk, posedge rst) begin
      if (rst) begin
         acc_exp_reg2 <= {(EXP_W + 2) {1'b0}};
         acc_man_reg2 <= {(ACC_W + EXTRA + 1) {1'b0}};
      end else begin
         acc_exp_reg2 <= B_exp_int;
         acc_man_reg2 <= B_full;
      end
   end

   // Special cases: sticky over one accumulation, aligned with the result
   localparam SPECIAL_DELAY = 6;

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

   reg [FL_W-1:0] acc_flags;
   reg [FL_W*SPECIAL_DELAY-1:0] flags_pipe;
   wire [FL_W-1:0] acc_merge = {
      acc_flags[FL_W-1-:2] & term_flags[FL_W-1-:2], acc_flags[FL_W-3:0] | term_flags[FL_W-3:0]
   };
   always @(posedge clk, posedge rst) begin
      if (rst) begin
         acc_flags  <= {FL_W{1'b0}};
         flags_pipe <= {(FL_W * SPECIAL_DELAY) {1'b0}};
      end else begin
         // NaN and infinities are sticky; a signed zero needs every term to be a zero
         // of that sign, so the result keeps that sign in every rounding mode
         if (valid_i) acc_flags <= valid_d1 ? acc_merge : term_flags;
         flags_pipe <= {flags_pipe[FL_W*SPECIAL_DELAY-FL_W-1:0], acc_flags};
      end
   end

   wire [FL_W-1:0] res_flags = flags_pipe[FL_W*SPECIAL_DELAY-1-:FL_W];
   generate
      if (!IEEE) begin : gen_no_specials_special
         // a NaN, or -0 or +0 for zeros of one sign
         wire special = |res_flags;
         assign res_special = {~special ? 2'b00 : res_flags[0] ? 2'b01 : 2'b11, res_flags[1]};
      end else begin : gen_ieee_special
         wire       res_nan = res_flags[0] | (res_flags[1] & res_flags[2]);

         wire       special = |res_flags;
         // a NaN, -0 or +0 for streams of signed zeros, or an infinity
         wire       res_zero = res_flags[3] | res_flags[4];
         assign res_special = {
            ~special ? 2'b00 : res_nan ? 2'b01 : res_zero ? 2'b11 : 2'b10,
            res_flags[3] | (~res_flags[4] & res_flags[2])
         };
      end
   endgenerate

   // Convert final result to sign-magnitude
   wire res_sign_int = acc_man_reg[ACC_W+EXTRA];
   // the leading sign bits of the accumulator are the leading zeros of its XOR with the sign

   // exponent at which the normalized result has the subnormal exponent (1)
   localparam [EXP_W+1:0] EXP_MIN = -(LGUARD_W + 2);
   localparam RSHIFT_LIM = MAN_W + 2;
   localparam RSH_W = $clog2(RSHIFT_LIM + 1);

   // Normalize
   localparam LSC_W = $clog2(ACC_W + EXTRA + 1);
   localparam OFFSET = LGUARD_W + 4;  // the top accumulator bit has weight 2**(OFFSET-1)

   // the top bit of the XOR is always 0, so cls counts the bits below it: the leading sign
   // bits are lsc + 1, and the shifts and exponents below take that 1 as a constant
   wire [LSC_W-1:0] lsc;
   cls #(
      .DATA_W(ACC_W + EXTRA)
   ) cls0 (
      .data_in (acc_man_reg[ACC_W+EXTRA-1:0] ^ {(ACC_W + EXTRA) {res_sign_int}}),
      .data_out(lsc)
   );

   wire [EXP_W+1:0] exp_diff = EXP_MIN[EXP_W+1:0] + 1'b1 - acc_exp_reg + lsc;

   wire [EXP_W:0] exp_adjust;
   wire [MAN_W+EXTRA-1:0] man_adjust;
   generate
      if (SUB) begin : gen_sub_out
         wire [EXP_W+1:0] exp_diff2 = EXP_MIN[EXP_W+1:0] - acc_exp_reg;
         wire [EXP_W+1:0] exp_diff2_1 = acc_exp_reg - EXP_MIN[EXP_W+1:0] - 1'b1;

         // the left shift less 1
         wire [EXP_W+1:0] lshift = exp_diff[EXP_W+1] ? lsc : exp_diff2_1;

         wire [RSH_W-1:0] rshift = (exp_diff2 > RSHIFT_LIM) ? RSHIFT_LIM[RSH_W-1:0] :
            exp_diff2[RSH_W-1:0];
         wire [ACC_W+EXTRA+RSHIFT_LIM:0] man_rsht = $signed({acc_man_reg, {RSHIFT_LIM{1'b0}}}) >>> rshift;

         // never negative and below 2**(EXP_W+1), so computed in EXP_W+1 bits
         wire [EXP_W:0] exp_norm = acc_exp_reg[EXP_W:0] - lshift[EXP_W:0] + (OFFSET - 2);
         wire [ACC_W+EXTRA:0] man_rsht_st = {
            man_rsht[ACC_W+EXTRA+RSHIFT_LIM:RSHIFT_LIM+1], |man_rsht[RSHIFT_LIM:0]
         };
         wire [ACC_W+EXTRA:0] man_norm = exp_diff2[EXP_W+1] ?
            {acc_man_reg[ACC_W+EXTRA-1:0], 1'b0} << lshift : man_rsht_st;

         assign exp_adjust = exp_norm;
         assign man_adjust = {
            man_norm[ACC_W+EXTRA-:MAN_W+EXTRA-1], |man_norm[ACC_W+EXTRA-(MAN_W+EXTRA-1):0]
         };
      end else begin : gen_flush_out
         // full normalization; below the normal range (exp_diff > 0) the result is zero
         wire tiny = ~exp_diff[EXP_W+1] & (exp_diff != 0);
         wire [EXP_W:0] exp_norm = acc_exp_reg[EXP_W:0] - lsc + (OFFSET - 2);
         // the normalized accumulator without its sign bit
         wire [ACC_W+EXTRA-1:0] man_norm = acc_man_reg[ACC_W+EXTRA-1:0] << lsc;

         assign exp_adjust = tiny ? {(EXP_W + 1) {1'b0}} : exp_norm;
         assign man_adjust = tiny ? {(MAN_W + EXTRA) {1'b0}} : {
            man_norm[ACC_W+EXTRA-1-:MAN_W+EXTRA-1], |man_norm[ACC_W+EXTRA-1-(MAN_W+EXTRA-1):0]
         };
      end
   endgenerate

   // pipeline stage 5
   reg valid_d5, valid_d6;
   always @(posedge clk, posedge rst) begin
      if (rst) begin
         res_sign <= 1'b0;
         res_exp  <= {(EXP_W + 1) {1'b0}};
         res_man  <= {(MAN_W + EXTRA) {1'b0}};

         valid_d5 <= 1'b0;
         valid_d6 <= 1'b0;
         valid_o  <= 1'b0;
      end else begin
         res_sign <= res_sign_int;
         res_exp  <= exp_adjust;
         res_man  <= man_adjust;

         valid_d5 <= valid_d4;
         valid_d6 <= valid_d5;
         valid_o  <= valid_d6 & ~valid_d5;
      end
   end


endmodule
