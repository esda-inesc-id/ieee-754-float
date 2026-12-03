`timescale 1ns / 1ps

module fpu #(
   parameter DATA_W = 32,
   parameter EXP_W  = 8
) (
   input clk,
   input rst,

   input  valid_i,
   output valid_o,

   // rounding mode, sampled with valid_i; see round.v for the encoding
   input [2:0] rnd_mode,

   input [1:0] funct,

   input [DATA_W-1:0] op_a,
   input [DATA_W-1:0] op_b,

   output [DATA_W-1:0] res
);

   // mantissa width, including the hidden bit
   localparam MAN_W = DATA_W - EXP_W;
   localparam EXTRA = 3;

   wire             add = ~funct[1];
   wire             mul = funct[1] & ~funct[0];
   wire             div = funct[1] & funct[0];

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

   wire                 add_valid_i = valid_i & add;
   wire                 add_valid_o;
   wire                 op_b_sign_int = op_b_sign ^ funct[0];
   wire                 add_sign;
   wire [    EXP_W-1:0] add_exp;
   wire [MAN_W+EXTRA:0] add_man;
   wire [        2:0] add_res_special;
   fadd_core #(
      .EXP_W(EXP_W),
      .MAN_W(DATA_W - EXP_W)
   ) add0 (
      .clk(clk),
      .rst(rst),

      .valid_i(add_valid_i),
      .valid_o(add_valid_o),

      .op_a_sign(op_a_sign),
      .op_a_exp (op_a_exp),
      .op_a_man (op_a_man),

      .op_a_nan(op_a_nan),
      .op_a_inf(op_a_inf),
      .op_a_zero(op_a_zero),

      .op_b_sign(op_b_sign_int),
      .op_b_exp (op_b_exp),
      .op_b_man (op_b_man),

      .op_b_nan(op_b_nan),
      .op_b_inf(op_b_inf),
      .op_b_zero(op_b_zero),
      .res_special(add_res_special),

      .res_sign(add_sign),
      .res_exp (add_exp),
      .res_man (add_man)
   );

   wire               mul_valid_i = valid_i & mul;
   wire               mul_valid_o;
   wire               mul_sign;
   wire [  EXP_W+1:0] mul_exp;
   wire [2*MAN_W-1:0] mul_man;
   wire [      2:0] mul_res_special;
   fmul_core #(
      .EXP_W  (EXP_W),
      .MAN_W  (DATA_W - EXP_W),
      .OUT_REG(1),
      .PRENORM(0)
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

   wire               div_valid_i = valid_i & div;
   wire               div_valid_o;
   wire               div_sign;
   wire [  EXP_W+1:0] div_exp;
   wire [MAN_W+EXTRA:0] div_man;
   wire [      2:0] div_res_special;
   fdivsqrt_core #(
      .EXP_W(EXP_W),
      .MAN_W(DATA_W - EXP_W),
      .SQRT (0)
   ) div0 (
      .clk(clk),
      .rst(rst),

      .valid_i(div_valid_i),
      .valid_o(div_valid_o),

      .sqrt(1'b0),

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
      .res_nv     (),
      .res_dz     (),

      .res_sign(div_sign),
      .res_exp (div_exp),
      .res_man (div_man)
   );

   // add and mul have equal latency, so at most one has a result in each cycle
   wire add_sel = add_valid_o;
   wire mul_sel = mul_valid_o;
   wire [     2:0] res_special_int = add_sel ? add_res_special :
      mul_sel ? mul_res_special :
      div_res_special;

   wire pack_valid_i = add_valid_o | mul_valid_o | div_valid_o;

   wire op_sign = add_sel ? add_sign : mul_sel ? mul_sign : div_sign;

   wire [EXP_W+1:0] op_exp = add_sel ? {2'd0, add_exp} : mul_sel ? mul_exp : div_exp;

   wire [2*MAN_W-1:0] op_man = add_sel ? {add_man, {(MAN_W-EXTRA-1){1'b0}}} :
      mul_sel ? mul_man :
      {div_man, {(MAN_W-EXTRA-1){1'b0}}};

   // Rounding mode, delayed to the pack input (add or mul)
   localparam RND_DLY = 3;
   reg [3*RND_DLY-1:0] rnd_pipe;
   always @(posedge clk, posedge rst) begin
      if (rst) begin
         rnd_pipe <= {(3 * RND_DLY) {1'b0}};
      end else begin
         rnd_pipe <= {rnd_pipe[3*RND_DLY-4:0], rnd_mode};
      end
   end
   wire [2:0] pack_rnd_mode = rnd_pipe[3*RND_DLY-1-:3];

   // Rounding mode of a division, captured with its valid_i
   reg [2:0] div_rnd_mode;
   always @(posedge clk, posedge rst) begin
      if (rst) begin
         div_rnd_mode <= 3'd0;
      end else if (div_valid_i) begin
         div_rnd_mode <= rnd_mode;
      end
   end

   // one pack, with its normalization stage, for add, mul and div
   pack #(
      .DATA_W (DATA_W),
      .EXP_W  (EXP_W),
      .NORM   (1),
      .MAN_W  (DATA_W - EXP_W),
      .IN_W   (2 * (DATA_W - EXP_W)),
      .RSHIFT (1),
      .LZC_W  ((2 * (DATA_W - EXP_W))),
      .EXP_I_W(EXP_W + 1),
      .INV    (0),
      .SPECIAL(0)
   ) pack0 (
      .clk(clk),
      .rst(rst),

      .valid_i(pack_valid_i),
      .valid_o(valid_o),
      .rnd_mode(div_valid_o ? div_rnd_mode : pack_rnd_mode),
      .res_special_i(res_special_int),

      .sign_i(op_sign),
      .exp_i (op_exp),
      .man_i (op_man),

      .data_o(res)
   );

endmodule
