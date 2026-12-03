`timescale 1ns / 1ps

// Conversions between INT_W-bit integers and a floating-point format, as the RISC-V F and
// D instructions fcvt.s.w, fcvt.s.wu, fcvt.w.s and fcvt.wu.s: funct[1] 0 converts the
// integer op_a to a float, 1 the float op_a to an integer; funct[0] 1 takes the integer
// unsigned. Every result is rounded in rnd_mode (round.v's encoding). A float out of the
// integer's range saturates as in RISC-V, with NV: to the largest integer for a NaN or
// above, to the smallest below (0 unsigned). Three pipeline stages: the result and its
// exceptions flags {NV, DZ, OF, UF, NX} (RISC-V fflags order) come with valid_o, 3 clock
// cycles after the operand. INT_W must not exceed the format's bias (binary32 and
// binary64 with 32-bit integers): every integer is then in the float's range.
module fcvt #(
   parameter DATA_W = 32,
   parameter EXP_W  = 8,
   parameter INT_W  = 32,
   // width of op_a and res: a float or an integer, in the low bits
   parameter W      = DATA_W > INT_W ? DATA_W : INT_W
) (
   input clk,
   input rst,

   input  valid_i,
   output valid_o,

   input [2:0] rnd_mode,
   input [1:0] funct,

   input      [W-1:0] op_a,
   output reg [W-1:0] res,
   output reg [  4:0] flags
);

   localparam MAN_W = DATA_W - EXP_W;  // with the hidden bit
   localparam F_W = MAN_W - 1;
   localparam BIAS = 2 ** (EXP_W - 1) - 1;
   localparam LZ_W = $clog2(INT_W + 1);
   localparam [2:0] RTZ = 3'd1, RDN = 3'd2, RUP = 3'd3, RMM = 3'd4;
   // the float to integer alignment: the hidden bit at the integer's low bit, with room
   // below for the fraction shifted right by up to MAN_W + 3
   localparam XW = INT_W + 2 * MAN_W + 2;
   localparam XP = 2 * MAN_W + 2;  // the integer's low bit
   // an integer wider than the significand is rounded to a float; a narrower one is exact
   localparam ROUND_I = INT_W > MAN_W;
   // the integer normalized, as the significand with guard, round and sticky bits, or whole
   localparam IS_W = ROUND_I ? MAN_W + 3 : INT_W;
   localparam ESH_W = $clog2(MAN_W + 4);
   localparam LSH_W = $clog2(INT_W);

   // an elaboration error when an integer can exceed the float's range
   generate
      if (INT_W > BIAS) begin : gen_int_w_above_bias
         fcvt_INT_W_exceeds_the_bias_of_the_format error_int_w ();
      end
      if (INT_W > MAN_W && INT_W < MAN_W + 3) begin : gen_int_w_unsupported
         fcvt_INT_W_within_2_bits_above_the_significand_is_unsupported error_int_w ();
      end
   endgenerate

   //
   // Stage 1: the integer's magnitude and leading zeros; the float unpacked
   //
   wire [INT_W-1:0] int_in = op_a[INT_W-1:0];
   wire             i_neg = ~funct[0] & int_in[INT_W-1];
   wire [INT_W-1:0] i_mag = i_neg ? -int_in : int_in;
   wire [ LZ_W-1:0] i_lz;
   cls #(
      .DATA_W(INT_W)
   ) cls0 (
      .data_in (i_mag),
      .data_out(i_lz)
   );

   wire             f_sign;
   wire [EXP_W-1:0] f_exp;
   wire [MAN_W-1:0] f_man;
   wire             f_nan;
   unpack #(
      .SUBNORMALS(1),
      .DATA_W (DATA_W),
      .EXP_W  (EXP_W),
      .MAN_W  (DATA_W - EXP_W),
      .SPECIAL(0)
   ) unpack0 (
      .data_i  (op_a[DATA_W-1:0]),
      .nan     (f_nan),
      .snan    (),
      .infinite(),
      .zero    (),
      .sign    (f_sign),
      .exponent(f_exp),
      .mantissa(f_man)
   );
   // the unbiased exponent: the float is f_man * 2**(f_e - F_W)
   wire [EXP_W:0] f_e = {1'b0, f_exp} - BIAS;

   reg [2:0] rnd_mode1, rnd_mode2;
   reg [1:0] funct1, funct2;
   reg valid1, valid2, valid3;
   reg i_neg1;
   reg [INT_W-1:0] i_mag1;
   reg [LZ_W-1:0] i_lz1;
   // a NaN converts as a positive overflow
   reg f_neg1;
   reg [MAN_W-1:0] f_man1;
   reg [EXP_W:0] f_e1;
   always @(posedge clk, posedge rst) begin
      if (rst) begin
         valid1    <= 1'b0;
         rnd_mode1 <= 3'd0;
         funct1    <= 2'd0;
         i_neg1    <= 1'b0;
         i_mag1    <= {INT_W{1'b0}};
         i_lz1     <= {LZ_W{1'b0}};
         f_neg1    <= 1'b0;
         f_man1    <= {MAN_W{1'b0}};
         f_e1      <= {(EXP_W + 1) {1'b0}};
      end else begin
         valid1    <= valid_i;
         rnd_mode1 <= rnd_mode;
         funct1    <= funct;
         i_neg1    <= i_neg;
         i_mag1    <= i_mag;
         i_lz1     <= i_lz;
         f_neg1    <= f_sign & ~f_nan;
         f_man1    <= f_man;
         f_e1      <= f_e;
      end
   end

   //
   // Stage 2: the integer normalized; the float aligned to the integer's bits
   //
   wire [INT_W-1:0] i_norm = i_mag1 << i_lz1;
   wire [ IS_W-1:0] i_sig;
   generate
      if (ROUND_I) begin : gen_i_round
         assign i_sig = {i_norm[INT_W-1-:MAN_W+2], |i_norm[INT_W-MAN_W-3:0]};
      end else begin : gen_i_exact
         assign i_sig = i_norm;
      end
   endgenerate
   // the float's biased exponent; a zero has exponent field 0
   wire [EXP_W-1:0] i_exp = ~|i_mag1 ? {EXP_W{1'b0}} : BIAS + INT_W - 1 - i_lz1;

   // at least 2**INT_W: out of range of both integers
   wire f_big = ~f_e1[EXP_W] & (f_e1 >= INT_W);
   // shifted left by the exponent, or right by its negation, at most MAN_W + 3 (then
   // every bit is below the round bit)
   wire [EXP_W:0] f_e_neg = -f_e1;
   wire [ESH_W-1:0] f_rsh = (f_e_neg > MAN_W + 3) ? MAN_W + 3 : f_e_neg[ESH_W-1:0];
   wire [XW-1:0] f_x = f_e1[EXP_W] ?
      {{(INT_W - 1) {1'b0}}, f_man1, {(MAN_W + 3) {1'b0}}} >> f_rsh :
      {{(INT_W - 1) {1'b0}}, f_man1, {(MAN_W + 3) {1'b0}}} << f_e1[LSH_W-1:0];
   wire [INT_W-1:0] f_int = f_x[XP+:INT_W];
   wire [2:0] f_grs = {f_x[XP-1], f_x[XP-2], |f_x[XP-3:0]};

   reg i_neg2, f_neg2, f_big2;
   reg [IS_W-1:0] i_sig2;
   reg [EXP_W-1:0] i_exp2;
   reg [INT_W-1:0] f_int2;
   reg [2:0] f_grs2;
   always @(posedge clk, posedge rst) begin
      if (rst) begin
         valid2    <= 1'b0;
         rnd_mode2 <= 3'd0;
         funct2    <= 2'd0;
         i_neg2    <= 1'b0;
         i_sig2    <= {IS_W{1'b0}};
         i_exp2    <= {EXP_W{1'b0}};
         f_neg2    <= 1'b0;
         f_big2    <= 1'b0;
         f_int2    <= {INT_W{1'b0}};
         f_grs2    <= 3'd0;
      end else begin
         valid2    <= valid1;
         rnd_mode2 <= rnd_mode1;
         funct2    <= funct1;
         i_neg2    <= i_neg1;
         i_sig2    <= i_sig;
         i_exp2    <= i_exp;
         f_neg2    <= f_neg1;
         f_big2    <= f_big;
         f_int2    <= f_int;
         f_grs2    <= f_grs;
      end
   end

   //
   // Stage 3: rounding, one decision for either direction, and the saturation
   //
   wire to_int = funct2[1];
   wire sign = to_int ? f_neg2 : i_neg2;
   wire i_lsb;
   wire [2:0] i_grs;
   wire lsb = to_int ? f_int2[0] : i_lsb;
   wire [2:0] grs = to_int ? f_grs2 : i_grs;
   wire inexact = |grs;
   reg up;
   always @* begin
      case (rnd_mode2)
         RTZ:     up = 1'b0;
         RDN:     up = sign & inexact;
         RUP:     up = ~sign & inexact;
         RMM:     up = grs[2];
         default: up = grs[2] & (lsb | grs[1] | grs[0]);
      endcase
   end

   // to a float: rounded, a carry out of the significand incrementing the exponent; or
   // exact, the integer's bits below its leading one as the fraction
   wire [DATA_W-1:0] to_float;
   generate
      if (ROUND_I) begin : gen_f_round
         assign i_lsb = i_sig2[3];
         assign i_grs = i_sig2[2:0];
         wire [MAN_W:0] i_man_r = {1'b0, i_sig2[MAN_W+2:3]} + up;
         wire [EXP_W-1:0] i_exp_r = i_exp2 + i_man_r[MAN_W];
         wire [F_W-1:0] i_frac_r = i_man_r[MAN_W] ? i_man_r[F_W:1] : i_man_r[F_W-1:0];
         assign to_float = {i_neg2, i_exp_r, i_frac_r};
      end else begin : gen_f_exact
         assign i_lsb = 1'b0;
         assign i_grs = 3'b000;
         // padded below with F_W - INT_W + 1 zeros, when there are any
         if (F_W > INT_W - 1) begin : gen_pad
            assign to_float = {i_neg2, i_exp2, i_sig2[INT_W-2:0], {(F_W - INT_W + 1) {1'b0}}};
         end else begin : gen_full
            assign to_float = {i_neg2, i_exp2, i_sig2[INT_W-2:0]};
         end
      end
   endgenerate

   // to an integer: the rounded magnitude, then the range
   wire [INT_W:0] f_mag = f_int2 + up;
   wire uns = funct2[0];
   // unsigned: above the largest, or a negative that is not rounded to zero
   wire ovf_u = f_big2 | f_mag[INT_W] | (f_neg2 & |f_mag);
   // signed: above 2**(INT_W-1)-1, or below -2**(INT_W-1)
   wire ovf_s = f_big2 | f_mag[INT_W] |
                (f_mag[INT_W-1] & (~f_neg2 | (|f_mag[INT_W-2:0])));
   wire invalid = uns ? ovf_u : ovf_s;
   wire [INT_W-1:0] int_sat = uns ? {INT_W{~f_neg2}} : {f_neg2, {(INT_W - 1) {~f_neg2}}};
   wire [INT_W-1:0] to_integer = invalid ? int_sat :
                                f_neg2 ? -f_mag[INT_W-1:0] : f_mag[INT_W-1:0];

   // the result, the narrower one zero-extended to W (no replication when the widths match)
   wire [W-1:0] res_d;
   generate
      if (DATA_W > INT_W) begin : gen_res_float_w
         assign res_d = to_int ? {{(W - INT_W) {1'b0}}, to_integer} : to_float;
      end else if (INT_W > DATA_W) begin : gen_res_int_w
         assign res_d = to_int ? to_integer : {{(W - DATA_W) {1'b0}}, to_float};
      end else begin : gen_res_same_w
         assign res_d = to_int ? to_integer : to_float;
      end
   endgenerate

   always @(posedge clk, posedge rst) begin
      if (rst) begin
         valid3 <= 1'b0;
         res    <= {W{1'b0}};
         flags  <= 5'd0;
      end else begin
         valid3 <= valid2;
         res    <= res_d;
         flags  <= to_int ? {invalid, 3'b000, inexact & ~invalid} : {4'b0000, inexact};
      end
   end
   assign valid_o = valid3;

endmodule
