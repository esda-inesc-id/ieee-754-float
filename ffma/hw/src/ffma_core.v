`timescale 1ns / 1ps

// Fused multiply-add datapath: a*b + c with one rounding (in pack). The exact product
// and c are aligned as magnitudes, the smaller one with a sticky bit, then added in two's
// complement and normalized as in fmac_core.
module ffma_core #(
   parameter EXP_W      = 8,
   parameter MAN_W      = 24,
   // 1: IEEE 754 with subnormals. 0: the operands are normalized or zero, and results below
   // the normal range are flushed to zero (as in fmac_core). IEEE 754 only (FORMAT 0)
   parameter SUBNORMALS = 1,
   // the number format of the wrapper: 0 IEEE 754; 1 posit, 2 PT-Float (FORMAT_* below), each
   // with one unsigned zero and one (quiet) NaN: the infinity and signaling-NaN inputs are
   // unused, without logic, and no result is infinite. Their wrappers size EXP_W so that
   // every operand and product exponent (and ffma's result) is a normal exponent: no logic
   // for products out of that range
   parameter FORMAT = 0,
   // other formats: the largest exponent difference of the terms (as diff_exp below: the
   // product's less c's, or c's less the product's less 1) that the wrapper's operands give;
   // the alignment shifts no further, and only the bits such shifts drop make the sticky
   // bit. 0: any difference (IEEE 754)
   parameter DIFF_MAX = 0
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

   input             op_c_sign,
   input [EXP_W-1:0] op_c_exp,
   input [MAN_W-1:0] op_c_man,
   input             op_c_nan,
   input             op_c_inf,
   input             op_c_zero,

   // special result code {kind, sign}, as in pack
   output [       2:0] res_special,

   output reg               res_sign,
   // never negative and below 2**(EXP_W+1); in other formats a normal exponent, EXP_W bits
   output reg [(FORMAT == 0 ? EXP_W : EXP_W - 1):0] res_exp,
   output reg [MAN_W+3-1:0] res_man
);

   localparam FORMAT_IEEE = 0, FORMAT_POSIT = 1, FORMAT_PTFLOAT = 2;
   localparam IEEE = FORMAT == FORMAT_IEEE;

   localparam EXTRA = 3;
   localparam LGUARD_W = 0;
   localparam ACC_W = 2 * MAN_W + 1;

   localparam BIAS = 2 ** (EXP_W - 1) - 1;
   // exponent of a zero term: below any real one
   localparam [EXP_W+1:0] EXP_ZERO = -({2'b01, {EXP_W{1'b0}}} + 2 * MAN_W);
   localparam SUB = IEEE && SUBNORMALS;
   // the terms' exponents: in IEEE 754 two bits wider and signed, for products out of the
   // normal range and EXP_ZERO; in other formats normal exponents, zero terms flagged
   localparam TE_W = IEEE ? EXP_W + 2 : EXP_W;
   // their difference, and the result's exponent
   localparam DE_W = IEEE ? EXP_W + 2 : EXP_W + 1;
   localparam RE_W = IEEE ? EXP_W + 1 : EXP_W;

   // pipeline stage 1
   reg A_sign_reg, B_sign_reg, C_sign_reg;
   reg [EXP_W-1:0] A_exp_reg1, B_exp_reg1, C_exp_reg1;
   reg [MAN_W-1:0] A_man_reg1, B_man_reg1, C_man_reg1;
   reg valid_d1;

   // the significands, normalized with subnormals so that subnormal operands keep full
   // precision, and the exponents of the product and of c
   wire [MAN_W-1:0] A_man_n, B_man_n, C_man_n;
   wire [TE_W-1:0] mul_exp_n, c_exp;
   localparam LZ_W = $clog2(MAN_W + 1);
   generate
      if (SUB) begin : gen_sub_in
         wire [LZ_W-1:0] A_lz, B_lz, C_lz;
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
         cls #(
            .DATA_W(MAN_W)
         ) cls_c (
            .data_in (op_c_man),
            .data_out(C_lz)
         );
         reg [LZ_W-1:0] A_lz_reg, B_lz_reg, C_lz_reg;
         always @(posedge clk, posedge rst) begin
            if (rst) begin
               A_lz_reg <= {LZ_W{1'b0}};
               B_lz_reg <= {LZ_W{1'b0}};
               C_lz_reg <= {LZ_W{1'b0}};
            end else begin
               A_lz_reg <= A_lz;
               B_lz_reg <= B_lz;
               C_lz_reg <= C_lz;
            end
         end
         assign A_man_n = op_a_man << A_lz;
         assign B_man_n = op_b_man << B_lz;
         assign C_man_n = op_c_man << C_lz;
         assign mul_exp_n = {2'd0, A_exp_reg1} + {2'd0, B_exp_reg1} - BIAS - A_lz_reg - B_lz_reg;
         wire [EXP_W+1:0] c_exp_n = {2'd0, C_exp_reg1} - C_lz_reg;
         assign c_exp = ~|C_man_reg1 ? EXP_ZERO : c_exp_n;
      end else begin : gen_norm_in
         assign A_man_n = op_a_man;
         assign B_man_n = op_b_man;
         assign C_man_n = op_c_man;
         if (IEEE) begin : gen_ieee_exp
            assign mul_exp_n = {2'd0, A_exp_reg1} + {2'd0, B_exp_reg1} - BIAS;
            assign c_exp = ~|C_man_reg1 ? EXP_ZERO : {2'd0, C_exp_reg1};
         end else begin : gen_fmt_exp
            assign mul_exp_n = A_exp_reg1 + B_exp_reg1 - BIAS[EXP_W-1:0];
            assign c_exp = C_exp_reg1;
         end
      end
   endgenerate

   always @(posedge clk, posedge rst) begin
      if (rst) begin
         A_sign_reg <= 1'b0;
         B_sign_reg <= 1'b0;
         C_sign_reg <= 1'b0;
         A_exp_reg1 <= {EXP_W{1'b0}};
         B_exp_reg1 <= {EXP_W{1'b0}};
         C_exp_reg1 <= {EXP_W{1'b0}};
         A_man_reg1 <= {MAN_W{1'b0}};
         B_man_reg1 <= {MAN_W{1'b0}};
         C_man_reg1 <= {MAN_W{1'b0}};
         valid_d1   <= 1'b0;
      end else begin
         A_sign_reg <= op_a_sign;
         B_sign_reg <= op_b_sign;
         C_sign_reg <= op_c_sign;
         A_exp_reg1 <= op_a_exp;
         B_exp_reg1 <= op_b_exp;
         C_exp_reg1 <= op_c_exp;
         A_man_reg1 <= A_man_n;
         B_man_reg1 <= B_man_n;
         C_man_reg1 <= C_man_n;
         valid_d1   <= valid_i;
      end
   end

   // Multiplication, and c as the product c*1.0
   wire mul_zero = ~(|A_man_reg1 & |B_man_reg1);
   wire [TE_W-1:0] mul_exp;
   generate
      if (IEEE) begin : gen_ieee_mul_exp
         assign mul_exp = mul_zero ? EXP_ZERO : mul_exp_n;
      end else begin : gen_fmt_mul_exp
         assign mul_exp = mul_exp_n;
      end
   endgenerate
   wire [2*MAN_W-1:0] mul_man = A_man_reg1 * B_man_reg1;

   // pipeline stage 2
   reg P_sign_reg, Q_sign_reg;
   reg [TE_W-1:0] P_exp_reg, Q_exp_reg;
   reg [2*MAN_W-1:0] P_man_reg;
   // c's significand; as a product c*1.0 it is {1'b0, Q_man_reg, MAN_W-1 zeros}
   reg [MAN_W-1:0] Q_man_reg;
   reg valid_d2;
   always @(posedge clk, posedge rst) begin
      if (rst) begin
         P_sign_reg <= 1'b0;
         Q_sign_reg <= 1'b0;
         P_exp_reg  <= {TE_W{1'b0}};
         Q_exp_reg  <= {TE_W{1'b0}};
         P_man_reg  <= {(2 * MAN_W) {1'b0}};
         Q_man_reg  <= {MAN_W{1'b0}};
         valid_d2   <= 1'b0;
      end else begin
         P_sign_reg <= A_sign_reg ^ B_sign_reg;
         Q_sign_reg <= C_sign_reg;
         P_exp_reg  <= mul_exp;
         Q_exp_reg  <= c_exp;
         P_man_reg  <= mul_man;
         Q_man_reg  <= C_man_reg1;
         valid_d2   <= valid_d1;
      end
   end

   // Alignment of the magnitudes: the smaller term is shifted right with a sticky bit
   wire comp;
   generate
      if (IEEE) begin : gen_ieee_comp
         assign comp = $signed(P_exp_reg) >= $signed(Q_exp_reg);
      end else begin : gen_fmt_comp
         // a zero term is the smaller one, whatever its exponent
         reg P_zero_reg, Q_zero_reg;
         always @(posedge clk, posedge rst) begin
            if (rst) begin
               P_zero_reg <= 1'b0;
               Q_zero_reg <= 1'b0;
            end else begin
               P_zero_reg <= mul_zero;
               Q_zero_reg <= ~|C_man_reg1;
            end
         end
         assign comp = Q_zero_reg | (~P_zero_reg & (P_exp_reg >= Q_exp_reg));
      end
   endgenerate
   wire [TE_W-1:0] big_exp = comp ? P_exp_reg : Q_exp_reg;
   wire [DE_W-1:0] P_Q_exp = P_exp_reg - Q_exp_reg;
   wire [2*MAN_W-1:0] big_m = comp ? P_man_reg : {1'b0, Q_man_reg, {(MAN_W - 1) {1'b0}}};
   wire big_sign = comp ? P_sign_reg : Q_sign_reg;
   wire small_sign = comp ? Q_sign_reg : P_sign_reg;

   // In the word, the terms sit EXTRA bits above its least significant bit, the smaller one
   // shifted right by the exponent difference. That shift leaves the top bit 0: c's top bit
   // is 0 as a product, and the product is the smaller term only when the difference is 1 or
   // more. So the top bit is dropped: c is taken one bit higher and shifted by the
   // difference, the product shifted by the difference less 1 (~(P - Q) = Q - P - 1). A
   // shift of SH_LIM or more leaves only the sticky bit.
   // With DIFF_MAX (other formats), the shift saturates at DIFF_MAX when that is less: a
   // larger difference has a zero term (whose exponent is arbitrary) as the smaller one.
   localparam SH_FULL = 2 * MAN_W + EXTRA - 2;
   localparam SH_LIM = (!IEEE && DIFF_MAX > 0 && DIFF_MAX < SH_FULL) ? DIFF_MAX : SH_FULL;
   localparam SH_W = $clog2(SH_LIM + 1);
   wire [2*MAN_W-1:0] small_m = comp ? {Q_man_reg, {MAN_W{1'b0}}} : P_man_reg;
   wire [DE_W-1:0] diff_exp = comp ? P_Q_exp : ~P_Q_exp;
   wire [SH_W-1:0] shift = (diff_exp > SH_LIM) ? SH_LIM[SH_W-1:0] : diff_exp[SH_W-1:0];
   wire [ACC_W+EXTRA-3:0] small_al;
   // the sticky mask's width (other formats): small_m's bits j with j + EXTRA - 2 < shift,
   // the ST_W low bits (j < SH_LIM - EXTRA + 2), all of small_m without DIFF_MAX
   localparam ST_W = (SH_LIM - EXTRA + 2 < 2 * MAN_W) ? SH_LIM - EXTRA + 2 : 2 * MAN_W;
   generate
      if (IEEE) begin : gen_sticky_shift
         // the whole term shifted, the bits below the kept ones ORed (cheaper than a mask)
         wire [2*MAN_W+SH_LIM-1:0] small_in = {small_m, {SH_LIM{1'b0}}} >> shift;
         assign small_al = {small_in[2*MAN_W+SH_LIM-1-:2*MAN_W+EXTRA-2], |small_in[2*MAN_W-1:0]};
      end else begin : gen_sticky_mask
         // other formats leave the low bits of a whole shifted word never set (their products'
         // low zeros): only the kept bits are shifted, and the sticky bit comes from a mask
         wire [2*MAN_W+EXTRA-3:0] small_sh = {small_m, {(EXTRA - 2) {1'b0}}} >> shift;
         wire sticky;
         if (ST_W > 0) begin : gen_sticky
            wire [ST_W+EXTRA-3:0] keep = {(ST_W + EXTRA - 2) {1'b1}} << shift;
            assign sticky = |(small_m[ST_W-1:0] & ~keep[ST_W+EXTRA-3:EXTRA-2]);
         end else begin : gen_no_sticky
            // no shift drops a bit
            assign sticky = 1'b0;
         end
         assign small_al = {small_sh, sticky};
      end
   endgenerate

   // pipeline stage 3: the terms in one's complement, completed by the carries
   reg [TE_W-1:0] S_exp_reg;
   reg [ACC_W+EXTRA:0] S_a_reg, S_b_reg;
   reg cin_a, cin_b, valid_d3;
   always @(posedge clk, posedge rst) begin
      if (rst) begin
         S_exp_reg <= {TE_W{1'b0}};
         S_a_reg   <= {(ACC_W + EXTRA + 1) {1'b0}};
         S_b_reg   <= {(ACC_W + EXTRA + 1) {1'b0}};
         cin_a     <= 1'b0;
         cin_b     <= 1'b0;
         valid_d3  <= 1'b0;
      end else begin
         S_exp_reg <= big_exp;
         S_a_reg   <= {2'b00, big_m, {EXTRA{1'b0}}} ^ {(ACC_W + EXTRA + 1) {big_sign}};
         S_b_reg   <= {{3{small_sign}}, small_al ^ {(ACC_W + EXTRA - 2) {small_sign}}};
         cin_a     <= big_sign;
         cin_b     <= small_sign;
         valid_d3  <= valid_d2;
      end
   end

   // Addition, in two's complement
   wire [ACC_W+EXTRA:0] acc_man = S_a_reg + S_b_reg + cin_a + cin_b;

   // pipeline stage 4
   reg [TE_W-1:0] acc_exp_reg;
   reg [ACC_W+EXTRA:0] acc_man_reg;
   reg valid_d4;
   always @(posedge clk, posedge rst) begin
      if (rst) begin
         acc_exp_reg <= {TE_W{1'b0}};
         acc_man_reg <= {(ACC_W + 1 + EXTRA) {1'b0}};
         valid_d4    <= 1'b0;
      end else begin
         acc_exp_reg <= S_exp_reg;
         acc_man_reg <= acc_man;
         valid_d4    <= valid_d3;
      end
   end

   // Special cases, aligned with the result
   localparam SPECIAL_DELAY = 5;
   // {+0, -0, -inf, +inf, NaN}: a zero needs both terms to be zeros of that sign; in other
   // formats {+0, NaN}: the addend's zero is unsigned, so the sum is never -0
   localparam FL_W = IEEE ? 5 : 2;
   wire p_nan;
   wire p_sign = op_a_sign ^ op_b_sign;
   wire p_zero = (op_a_zero | op_b_zero) & ~p_nan;
   wire [FL_W-1:0] flags;
   generate
      if (!IEEE) begin : gen_no_specials_flags
         assign p_nan = op_a_nan | op_b_nan;
         assign flags = {p_zero & ~p_sign & op_c_zero, p_nan | op_c_nan};
      end else begin : gen_ieee_flags
         assign p_nan = op_a_nan | op_b_nan | (op_a_inf & op_b_zero) | (op_a_zero & op_b_inf);
         wire p_inf = (op_a_inf | op_b_inf) & ~p_nan;
         assign flags = {
            p_zero & ~p_sign & op_c_zero & ~op_c_sign, p_zero & p_sign & op_c_zero & op_c_sign,
            (p_inf & p_sign) | (op_c_inf & op_c_sign), (p_inf & ~p_sign) | (op_c_inf & ~op_c_sign),
            p_nan | op_c_nan
         };
      end
   endgenerate
   reg [FL_W*SPECIAL_DELAY-1:0] flags_pipe;
   always @(posedge clk, posedge rst) begin
      if (rst) flags_pipe <= {(FL_W * SPECIAL_DELAY) {1'b0}};
      else flags_pipe <= {flags_pipe[FL_W*SPECIAL_DELAY-FL_W-1:0], flags};
   end

   wire [FL_W-1:0] res_flags = flags_pipe[FL_W*SPECIAL_DELAY-1-:FL_W];
   generate
      if (!IEEE) begin : gen_no_specials_special
         // a NaN, or +0
         wire special = |res_flags;
         assign res_special = {~special ? 2'b00 : res_flags[0] ? 2'b01 : 2'b11, 1'b0};
      end else begin : gen_ieee_special
         wire       res_nan = res_flags[0] | (res_flags[1] & res_flags[2]);

         wire       special = |res_flags;
         // a NaN, -0 or +0 when both terms are zeros of one sign, or an infinity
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
   localparam EXP_MIN = -(LGUARD_W + 2);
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

   wire [RE_W-1:0] exp_adjust;
   wire [MAN_W+EXTRA-1:0] man_adjust;
   generate
      if (!IEEE) begin : gen_fmt_out
         // full normalization: every nonzero result is a normal number (the wrapper's
         // contract), and the wrapper's pack takes a zero significand for a zero, whatever the
         // exponent, so nothing is flushed
         wire [ACC_W+EXTRA-2:0] man_norm = (acc_man_reg[ACC_W+EXTRA-1:0] << lsc) >> 1;
         assign exp_adjust = acc_exp_reg - lsc + (OFFSET - 2);
         assign man_adjust = {
            man_norm[ACC_W+EXTRA-2-:MAN_W+EXTRA-1], |man_norm[ACC_W+EXTRA-2-(MAN_W+EXTRA-1):0]
         };
      end else if (SUBNORMALS) begin : gen_sub_out
         wire [EXP_W+1:0] exp_diff = EXP_MIN[EXP_W+1:0] + 1'b1 - acc_exp_reg + lsc;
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
         wire [EXP_W+1:0] exp_diff = EXP_MIN[EXP_W+1:0] + 1'b1 - acc_exp_reg + lsc;
         // full normalization; below the normal range (exp_diff > 0) the result is zero
         wire tiny = ~exp_diff[EXP_W+1] & (exp_diff != 0);
         wire [EXP_W:0] exp_norm = acc_exp_reg[EXP_W:0] - lsc + (OFFSET - 2);
         // the normalized accumulator without its sign bit and without its last bit, which
         // is 0: with no shift (lsc = 0) the sum is 4 or more, so c, below 2, was the smaller
         // term, shifted by at most MAN_W - 2 (4 less the product is 2**(2-MAN_W) or more),
         // and left no sticky bit (that takes a shift of MAN_W + EXTRA - 1 or more)
         wire [ACC_W+EXTRA-2:0] man_norm = (acc_man_reg[ACC_W+EXTRA-1:0] << lsc) >> 1;

         assign exp_adjust = tiny ? {(EXP_W + 1) {1'b0}} : exp_norm;
         assign man_adjust = tiny ? {(MAN_W + EXTRA) {1'b0}} : {
            man_norm[ACC_W+EXTRA-2-:MAN_W+EXTRA-1], |man_norm[ACC_W+EXTRA-2-(MAN_W+EXTRA-1):0]
         };
      end
   endgenerate

   // pipeline stage 5
   always @(posedge clk, posedge rst) begin
      if (rst) begin
         res_sign <= 1'b0;
         res_exp  <= {RE_W{1'b0}};
         res_man  <= {(MAN_W + EXTRA) {1'b0}};
         valid_o  <= 1'b0;
      end else begin
         res_sign <= res_sign_int;
         res_exp  <= exp_adjust;
         res_man  <= man_adjust;
         valid_o  <= valid_d4;
      end
   end


endmodule
