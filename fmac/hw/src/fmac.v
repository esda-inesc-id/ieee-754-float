`timescale 1ns / 1ps

module fmac #(
   parameter DATA_W   = 32,
   parameter EXP_W    = 8,
   parameter LGUARD_W = 0,
   parameter RGUARD_W = 0,
   // accumulator normalization step; see fmac_core.v
   parameter STEP     = 1,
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

   // rounding mode, sampled with the last product of a stream; see round.v for the encoding
   input [2:0] rnd_mode,

   input [DATA_W-1:0] op_a,
   input [DATA_W-1:0] op_b,

   output [DATA_W-1:0] res
);

   // mantissa width, including the hidden bit
   localparam MAN_W = DATA_W - EXP_W;
   // special values of the OCP format of the width: FINITE (no infinities, no NaN) below
   // 8 bits (FP4 E2M1, FP6 E3M2), FN (no infinities, one NaN) for FP8 E4M3, else IEEE
   localparam SPECIAL = DATA_W < 8 ? 2 : (DATA_W == 8 && EXP_W == 4) ? 1 : 0;
   localparam EXTRA = 3;

   wire             op_a_sign;
   wire [EXP_W-1:0] op_a_exp;
   wire [MAN_W-1:0] op_a_man;
   wire             op_a_nan;
   wire             op_a_inf;
   wire             op_a_zero;
   unpack #(
      .SUBNORMALS(SUBNORMALS),
      .DATA_W (DATA_W),
      .EXP_W  (EXP_W),
      .SPECIAL(SPECIAL),
      .MAN_W  (DATA_W - EXP_W)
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
      .SUBNORMALS(SUBNORMALS),
      .DATA_W (DATA_W),
      .EXP_W  (EXP_W),
      .SPECIAL(SPECIAL),
      .MAN_W  (DATA_W - EXP_W)
   ) unpack1 (
      .data_i(op_b),

      .nan     (op_b_nan),
      .infinite(op_b_inf),
      .zero    (op_b_zero),

      .sign    (op_b_sign),
      .exponent(op_b_exp),
      .mantissa(op_b_man)
   );

   wire                   mac_valid_i = valid_i;
   wire                   mac_valid_o;
   wire                   mac_sign;
   wire [        EXP_W:0] mac_exp;
   wire [MAN_W+EXTRA-1:0] mac_man;
   wire [            2:0] mac_res_special;

   // formats up to 16 bits: product, alignment and addition in one cycle into one
   // accumulator (fmac_core1); wider ones: the pipelined core with two interleaved
   // accumulators
   localparam LOOP1 = DATA_W <= 16;
   // cycles from the last product to the pack input, where the rounding mode is used
   localparam RND_DLY = LOOP1 ? 1 : 7;

   generate
      if (LOOP1) begin : gen_loop1
         fmac_core1 #(
            .EXP_W     (EXP_W),
            .MAN_W     (MAN_W),
            .LGUARD_W  (LGUARD_W),
            .RGUARD_W  (RGUARD_W),
            .SUBNORMALS(SUBNORMALS)
         ) mac0 (
            .clk(clk),
            .rst(rst),

            .valid_i(mac_valid_i),
            .valid_o(mac_valid_o),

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
            .res_special(mac_res_special),

            .res_sign(mac_sign),
            .res_exp (mac_exp),
            .res_man (mac_man)
         );
      end else begin : gen_pipe
         fmac_core #(
            .EXP_W     (EXP_W),
            .MAN_W     (MAN_W),
            .LGUARD_W  (LGUARD_W),
            .RGUARD_W  (RGUARD_W),
            .STEP      (STEP),
            .SUBNORMALS(SUBNORMALS)
         ) mac0 (
            .clk(clk),
            .rst(rst),

            .valid_i(mac_valid_i),
            .valid_o(mac_valid_o),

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
            .res_special(mac_res_special),

            .res_sign(mac_sign),
            .res_exp (mac_exp),
            .res_man (mac_man)
         );
      end
   endgenerate

   wire pack_valid_i = mac_valid_o;
   // Rounding mode, delayed to the pack input (mac, from the last product)
   wire [2:0] pack_rnd_mode;
   generate
      if (ROUNDING >= 0) begin : gen_rnd_fixed
         assign pack_rnd_mode = ROUNDING[2:0];
      end else if (RND_DLY == 1) begin : gen_rnd1
         reg [2:0] rnd_pipe;
         always @(posedge clk, posedge rst) begin
            if (rst) begin
               rnd_pipe <= 3'b000;
            end else begin
               rnd_pipe <= rnd_mode;
            end
         end
         assign pack_rnd_mode = rnd_pipe;
      end else begin : gen_rnd
         reg [3*RND_DLY-1:0] rnd_pipe;
         always @(posedge clk, posedge rst) begin
            if (rst) begin
               rnd_pipe <= {(3 * RND_DLY) {1'b0}};
            end else begin
               rnd_pipe <= {rnd_pipe[3*RND_DLY-4:0], rnd_mode};
            end
         end
         assign pack_rnd_mode = rnd_pipe[3*RND_DLY-1-:3];
      end
   endgenerate

   pack #(
      .DATA_W (DATA_W),
      .EXP_W  (EXP_W),
      .INV    (1),
      .SPECIAL(SPECIAL),
      .MAN_W  (DATA_W - EXP_W),
      .NORM   (0),
      .IN_W   (2 * (DATA_W - EXP_W)),
      .RSHIFT (1),
      .LZC_W  ((2 * (DATA_W - EXP_W))),
      .EXP_I_W(EXP_W + 1)
   ) pack0 (
      .clk(clk),
      .rst(rst),

      .valid_i(pack_valid_i),
      .valid_o(valid_o),
      .rnd_mode(pack_rnd_mode),
      .res_special_i(mac_res_special),

      .sign_i(mac_sign),
      .exp_i (mac_exp),
      .man_i (mac_man),

      .data_o(res)
   );

endmodule
