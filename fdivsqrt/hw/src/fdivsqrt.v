`timescale 1ns / 1ps

// Division op_a / op_b, or square root of op_a, rounded once, with the IEEE 754 exception
// flags; see fdivsqrt_core.v for the radix-4 SRT recurrence
module fdivsqrt #(
   parameter DATA_W = 32,
   parameter EXP_W  = 8
) (
   input clk,
   input rst,

   input  valid_i,
   output valid_o,

   // rounding mode and operation, sampled with valid_i; see round.v for the encoding of
   // rnd_mode; sqrt 1: the square root of op_a (op_b is ignored), 0: op_a / op_b
   input [2:0] rnd_mode,
   input       sqrt,

   input [DATA_W-1:0] op_a,
   input [DATA_W-1:0] op_b,

   output [DATA_W-1:0] res,
   // IEEE 754 exceptions of res, in RISC-V fflags order {NV, DZ, OF, UF, NX}: invalid (a
   // signaling NaN, 0/0, infinity/infinity, the root of a negative number), divide by zero
   // (a finite nonzero number over zero), overflow, underflow (tininess after rounding),
   // inexact
   output [       4:0] flags
);

   // mantissa width, including the hidden bit
   localparam MAN_W = DATA_W - EXP_W;
   localparam EXTRA = 3;

   wire             op_a_sign;
   wire [EXP_W-1:0] op_a_exp;
   wire [MAN_W-1:0] op_a_man;
   wire             op_a_nan;
   wire             op_a_snan;
   wire             op_a_inf;
   wire             op_a_zero;
   unpack #(
      .SUBNORMALS(1),
      .DATA_W (DATA_W),
      .EXP_W  (EXP_W),
      .MAN_W  (DATA_W - EXP_W),
      .SPECIAL(0)
   ) unpack0 (
      .data_i(op_a),

      .nan     (op_a_nan),
      .snan    (op_a_snan),
      .infinite(op_a_inf),
      .zero    (op_a_zero),

      .sign    (op_a_sign),
      .exponent(op_a_exp),
      .mantissa(op_a_man)
   );

   wire             op_b_sign;
   wire [EXP_W-1:0] op_b_exp;
   wire [MAN_W-1:0] op_b_man;
   wire             op_b_nan;
   wire             op_b_snan;
   wire             op_b_inf;
   wire             op_b_zero;
   unpack #(
      .SUBNORMALS(1),
      .DATA_W (DATA_W),
      .EXP_W  (EXP_W),
      .MAN_W  (DATA_W - EXP_W),
      .SPECIAL(0)
   ) unpack1 (
      .data_i(op_b),

      .nan     (op_b_nan),
      .snan    (op_b_snan),
      .infinite(op_b_inf),
      .zero    (op_b_zero),

      .sign    (op_b_sign),
      .exponent(op_b_exp),
      .mantissa(op_b_man)
   );

   wire               div_valid_i = valid_i;
   wire               div_valid_o;
   wire               div_sign;
   wire [  EXP_W+1:0] div_exp;
   wire [MAN_W+EXTRA:0] div_man;
   wire [      2:0] div_res_special;
   // NV and DZ hold from the core's result to the next one, past pack's two cycles
   wire               div_nv, div_dz;
   fdivsqrt_core #(
      .EXP_W(EXP_W),
      .MAN_W(DATA_W - EXP_W),
      .SQRT (1)
   ) div0 (
      .clk(clk),
      .rst(rst),

      .valid_i(div_valid_i),
      .valid_o(div_valid_o),

      .sqrt(sqrt),

      .op_a_sign(op_a_sign),
      .op_a_exp (op_a_exp),
      .op_a_man (op_a_man),

      .op_a_nan (op_a_nan),
      .op_a_snan(op_a_snan),
      .op_a_inf (op_a_inf),
      .op_a_zero(op_a_zero),

      .op_b_sign(op_b_sign),
      .op_b_exp (op_b_exp),
      .op_b_man (op_b_man),

      .op_b_nan (op_b_nan),
      .op_b_snan(op_b_snan),
      .op_b_inf (op_b_inf),
      .op_b_zero(op_b_zero),
      .res_special(div_res_special),
      .res_nv     (div_nv),
      .res_dz     (div_dz),

      .res_sign(div_sign),
      .res_exp (div_exp),
      .res_man (div_man)
   );
   // Rounding mode, captured with valid_i for the whole division
   reg [2:0] rnd_reg;
   always @(posedge clk, posedge rst) begin
      if (rst) begin
         rnd_reg <= 3'd0;
      end else if (valid_i) begin
         rnd_reg <= rnd_mode;
      end
   end

   wire [2:0] exc;
   pack #(
      .DATA_W (DATA_W),
      .EXP_W  (EXP_W),
      .NORM   (1),
      .IN_W   (MAN_W + EXTRA + 1),
      .LZC_W  (2),
      .MAN_W  (DATA_W - EXP_W),
      .RSHIFT (1),
      .EXP_I_W(EXP_W + 1),
      .INV    (0),
      .SPECIAL(0),
      // no quotient or root lies where tininess before and after rounding differ
      .UNDERFLOW(1)
   ) pack0 (
      .clk(clk),
      .rst(rst),

      .valid_i(div_valid_o),
      .valid_o(valid_o),
      .rnd_mode(rnd_reg),
      .res_special_i(div_res_special),

      .sign_i(div_sign),
      .exp_i (div_exp),
      .man_i (div_man),

      .data_o(res),
      .exc_o (exc)
   );
   assign flags = {div_nv, div_dz, exc};

endmodule
