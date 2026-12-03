`timescale 1ns / 1ps

module ffma #(
   parameter DATA_W = 32,
   parameter EXP_W  = 8,
   // 0: subnormal operands and results are flushed to zero (the AMD-like configurations)
   parameter SUBNORMALS = 1,
   // -1: the rounding mode is the rnd_mode input; 0 to 4: that mode only, and rnd_mode is
   // unused (the AMD-like configurations: nearest for ffma, toward zero for fmac)
   parameter ROUNDING = -1
) (
   input clk,
   input rst,

   input  valid_i,
   output valid_o,

   // rounding mode, sampled with the operands; see round.v for the encoding
   input [2:0] rnd_mode,

   // res = op_a * op_b + op_c, rounded once
   input [DATA_W-1:0] op_a,
   input [DATA_W-1:0] op_b,
   input [DATA_W-1:0] op_c,

   output [DATA_W-1:0] res,
   // IEEE 754 exceptions of res, in RISC-V fflags order {NV, DZ, OF, UF, NX}: invalid
   // (a signaling NaN operand, infinity times zero, or infinities of opposite signs
   // added), divide by zero (never here), overflow, underflow (tininess after
   // rounding), inexact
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
      .SUBNORMALS(SUBNORMALS),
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
      .SUBNORMALS(SUBNORMALS),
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

   wire             op_c_sign;
   wire [EXP_W-1:0] op_c_exp;
   wire [MAN_W-1:0] op_c_man;
   wire             op_c_nan;
   wire             op_c_snan;
   wire             op_c_inf;
   wire             op_c_zero;
   unpack #(
      .SUBNORMALS(SUBNORMALS),
      .DATA_W (DATA_W),
      .EXP_W  (EXP_W),
      .MAN_W  (DATA_W - EXP_W),
      .SPECIAL(0)
   ) unpack2 (
      .data_i(op_c),

      .nan     (op_c_nan),
      .snan    (op_c_snan),
      .infinite(op_c_inf),
      .zero    (op_c_zero),

      .sign    (op_c_sign),
      .exponent(op_c_exp),
      .mantissa(op_c_man)
   );

   wire                   fma_valid_i = valid_i;
   wire                   fma_valid_o;
   wire                   fma_sign;
   wire [        EXP_W:0] fma_exp;
   wire [MAN_W+EXTRA-1:0] fma_man;
   wire [          2:0] fma_res_special;
   ffma_core #(
      .EXP_W     (EXP_W),
      .MAN_W     (DATA_W - EXP_W),
      .SUBNORMALS(SUBNORMALS)
   ) fma0 (
      .clk(clk),
      .rst(rst),

      .valid_i(fma_valid_i),
      .valid_o(fma_valid_o),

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

      .op_c_sign(op_c_sign),
      .op_c_exp (op_c_exp),
      .op_c_man (op_c_man),
      .op_c_nan (op_c_nan),
      .op_c_inf (op_c_inf),
      .op_c_zero(op_c_zero),
      .res_special(fma_res_special),

      .res_sign(fma_sign),
      .res_exp (fma_exp),
      .res_man (fma_man)
   );

   wire pack_valid_i = fma_valid_o;
   // Rounding mode, delayed to the pack input
   localparam RND_DLY = 5;
   wire [2:0] pack_rnd_mode;
   generate
      if (ROUNDING < 0) begin : gen_rnd_in
         reg [3*RND_DLY-1:0] rnd_pipe;
         always @(posedge clk, posedge rst) begin
            if (rst) begin
               rnd_pipe <= {(3 * RND_DLY) {1'b0}};
            end else begin
               rnd_pipe <= {rnd_pipe[3*RND_DLY-4:0], rnd_mode};
            end
         end
         assign pack_rnd_mode = rnd_pipe[3*RND_DLY-1-:3];
      end else begin : gen_rnd_fixed
         assign pack_rnd_mode = ROUNDING[2:0];
      end
   endgenerate

   // Invalid operation, delayed with the rounding mode and then with pack's register
   wire       p_nan = op_a_nan | op_b_nan;
   wire       inf_zero = (op_a_inf & op_b_zero) | (op_a_zero & op_b_inf);
   wire       p_inf = (op_a_inf | op_b_inf) & ~p_nan & ~inf_zero;
   wire       invalid = op_a_snan | op_b_snan | op_c_snan | inf_zero |
                        (p_inf & op_c_inf & (op_a_sign ^ op_b_sign ^ op_c_sign));
   reg  [RND_DLY:0] nv_pipe;
   always @(posedge clk, posedge rst) begin
      if (rst) begin
         nv_pipe <= {(RND_DLY + 1) {1'b0}};
      end else begin
         nv_pipe <= {nv_pipe[RND_DLY-1:0], invalid};
      end
   end
   wire [2:0] exc;
   assign flags = {nv_pipe[RND_DLY], 1'b0, exc};

   pack #(
      .DATA_W (DATA_W),
      .EXP_W  (EXP_W),
      .INV    (1),
      .MAN_W  (DATA_W - EXP_W),
      .NORM   (0),
      .IN_W   (2 * (DATA_W - EXP_W)),
      .RSHIFT (1),
      .LZC_W  ((2 * (DATA_W - EXP_W))),
      .EXP_I_W(EXP_W + 1),
      .SPECIAL(0)
   ) pack0 (
      .clk(clk),
      .rst(rst),

      .valid_i(pack_valid_i),
      .valid_o(valid_o),
      .rnd_mode(pack_rnd_mode),
      .res_special_i(fma_res_special),

      .sign_i(fma_sign),
      .exp_i (fma_exp),
      .man_i (fma_man),

      .data_o(res),
      .exc_o (exc)
   );

endmodule
