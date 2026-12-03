`timescale 1ns / 1ps

module fmul #(
   parameter DATA_W = 32,
   parameter EXP_W  = 8
) (
   input clk,
   input rst,

   input  valid_i,
   output valid_o,

   // rounding mode, sampled with valid_i; see round.v for the encoding
   input [2:0] rnd_mode,

   input [DATA_W-1:0] op_a,
   input [DATA_W-1:0] op_b,

   output [DATA_W-1:0] res
);

   // mantissa width, including the hidden bit
   localparam MAN_W = DATA_W - EXP_W;

   wire             op_a_sign;
   wire [EXP_W-1:0] op_a_exp;
   wire [MAN_W-1:0] op_a_man;
   wire             op_a_nan;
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
      .infinite(op_b_inf),
      .zero    (op_b_zero),

      .sign    (op_b_sign),
      .exponent(op_b_exp),
      .mantissa(op_b_man)
   );

   wire               mul_valid_i = valid_i;
   wire               mul_valid_o;
   wire               mul_sign;
   wire [  EXP_W+1:0] mul_exp;
   wire [2*MAN_W-1:0] mul_man;
   wire [      2:0] mul_res_special;
   fmul_core #(
      .EXP_W  (EXP_W),
      .MAN_W  (DATA_W - EXP_W),
      .PRENORM(1),
      .OUT_REG(0)
   ) mul0 (
      .clk(clk),
      .rst(rst),

      .valid_i(mul_valid_i),
      .valid_o(mul_valid_o),

      .op_a_sign(op_a_sign),
      .op_a_exp (op_a_exp),
      .op_a_man (op_a_man),

      .op_a_nan (op_a_nan),
      .op_a_inf (op_a_inf),
      .op_a_zero(op_a_zero),

      .op_b_sign(op_b_sign),
      .op_b_exp (op_b_exp),
      .op_b_man (op_b_man),

      .op_b_nan (op_b_nan),
      .op_b_inf (op_b_inf),
      .op_b_zero(op_b_zero),
      .res_special(mul_res_special),

      .res_sign(mul_sign),
      .res_exp (mul_exp),
      .res_man (mul_man)
   );
   // Rounding mode, delayed to the pack input (mul)
   localparam RND_DLY = 2;
   reg [3*RND_DLY-1:0] rnd_pipe;
   always @(posedge clk, posedge rst) begin
      if (rst) begin
         rnd_pipe <= {(3 * RND_DLY) {1'b0}};
      end else begin
         rnd_pipe <= {rnd_pipe[3*RND_DLY-4:0], rnd_mode};
      end
   end
   wire [2:0] pack_rnd_mode = rnd_pipe[3*RND_DLY-1-:3];

   pack #(
      .DATA_W (DATA_W),
      .EXP_W  (EXP_W),
      .NORM   (1),
      .LZC_W  (1),
      .MAN_W  (DATA_W - EXP_W),
      .IN_W   (2 * (DATA_W - EXP_W)),
      .RSHIFT (1),
      .EXP_I_W(EXP_W + 1),
      .INV    (0),
      .SPECIAL(0)
   ) pack0 (
      .clk(clk),
      .rst(rst),

      .valid_i(mul_valid_o),
      .valid_o(valid_o),
      .rnd_mode(pack_rnd_mode),
      .res_special_i(mul_res_special),

      .sign_i(mul_sign),
      .exp_i (mul_exp),
      .man_i (mul_man),

      .data_o(res)
   );

endmodule
