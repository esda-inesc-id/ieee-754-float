`timescale 1ns / 1ps

// Division op_a / op_b or square root of op_a (sqrt), by one radix-4 SRT recurrence with the
// digits -2 to 2: two result bits per clock cycle (Ercegovac and Lang, Digital Arithmetic).
//
//   division:    d = b/2 and x = a/2 in [1/2, 1) (a, b the normalized significands);
//                w[0] = x/4, w[j+1] = 4 w[j] - q[j+1] d; Q = x / (4 d) = a / (4 b)
//   square root: x in [1/4, 1) (the significand scaled by the exponent's parity);
//                S[3] = sqrt(x) to 6 bits from a table, w[3] = 4**3 (x - S[3]**2) / 2,
//                w[j+1] = 4 w[j] - s[j+1] (S[j] + s[j+1] 4**-(j+1) / 2); S = sqrt(x)
//
// The residual w is in carry-save form (sum and carry words), modulo 2**(FR+1), with
// FR = 2 N + 1 fraction bits, which hold every value exactly. Each digit comes from a 6-fraction-bit estimate of 4 w and from the divisor's (d, or
// S[j]) 3 bits after its leading one, row 8 for S[j] >= 1, through one table for both
// operations: digit 2 at m2 = 50 + 6 r or above, 1 at m1 = 16 + 2 r, 0 at m0 = -18 - 2 r, -1
// at m-1 = -52 - 6 r, -2 below (in units of 1/64). Its bounds hold for division and, from
// j = 3, for the square root, whose S[j+1] and S[j] + s 4**-(j+1) / 2 differ from S[j] by at
// most 1/128, the widening the table was derived with; the table of S[3] keeps
// |sqrt(x) - S[3]| below (2/3) 4**-3. Q (the quotient or root) and QM = Q - 4**-j are
// formed on the fly; a negative final residual selects QM, and a nonzero one sets the
// sticky bit.
//
// Latency: N + 1 clock cycles for a division, N - 2 for a square root, with N = (MAN_W + 5) / 2
// iterations (14 for binary32), at least 5 (the estimate reads 9 bits of each residual word,
// down to bit FR - 8 >= 3), then norm and the rounding in pack. MAN_W is at least 4 (the
// divisor's 3 bits after its leading one), and at least 9 with SQRT (the table of S[3]).
module fdivsqrt_core #(
   parameter EXP_W = 8,
   parameter MAN_W = 24,
   // 1: division and square root; 0: division only (fpu), without the root's logic
   parameter SQRT  = 1,
   // the number format of the wrapper: 0 IEEE 754; 1 posit, 2 PT-Float (FORMAT_* below), each
   // with one unsigned zero and one (quiet) NaN: the infinity and signaling-NaN inputs are
   // unused, without logic, and no result is infinite (a nonzero number over zero is NaN,
   // with res_dz). Their wrappers size EXP_W so that
   // every operand and product exponent (and ffma's result) is a normal exponent: no logic
   // for products out of that range
   parameter FORMAT = 0
) (
   input clk,
   input rst,

   input  valid_i,
   output valid_o,

   // 1: the square root of op_a (op_b is ignored); 0: op_a / op_b (SQRT = 1 only)
   input sqrt,

   input             op_a_sign,
   input [EXP_W-1:0] op_a_exp,
   input [MAN_W-1:0] op_a_man,

   input op_a_nan,
   input op_a_snan,
   input op_a_inf,
   input op_a_zero,

   input             op_b_sign,
   input [EXP_W-1:0] op_b_exp,
   input [MAN_W-1:0] op_b_man,

   input op_b_nan,
   input op_b_snan,
   input op_b_inf,
   input op_b_zero,

   // The results are valid with valid_o and stay until the next valid_i
   // special result code {kind, sign}, as in pack
   output reg [       2:0] res_special,
   // invalid operation and division by zero (IEEE 754 exceptions NV and DZ)
   output reg              res_nv,
   output reg              res_dz,

   output reg             res_sign,
   output reg [EXP_W+1:0] res_exp,
   // result bits from weight 1 down to 2**-(MAN_W+2), then the sticky bit; norm reads the
   // top bit as weight 2, so res_exp is one less than the result's exponent
   output reg [MAN_W+3:0] res_man
);

   localparam FORMAT_IEEE = 0, FORMAT_POSIT = 1, FORMAT_PTFLOAT = 2;
   localparam IEEE = FORMAT == FORMAT_IEEE;

   localparam [EXP_W:0] BIAS = {2'b0, {(EXP_W - 1) {1'b1}}};
   localparam N = MAN_W < 5 ? 5 : (MAN_W + 5) / 2;
   localparam FR = 2 * N + 1;
   localparam LZ_W = $clog2(MAN_W + 1);

   generate
      if (MAN_W < 4) begin : gen_man_w_below_4
         fdivsqrt_core_MAN_W_below_4_is_unsupported error_man_w ();
      end
      if (SQRT && MAN_W < 9) begin : gen_sqrt_man_w_below_9
         fdivsqrt_core_SQRT_needs_MAN_W_of_9_or_more error_man_w ();
      end
   endgenerate



   // Special cases and exceptions
   // division: a NaN, a zero for a zero dividend or a finite number over infinity, or an
   // infinity; square root: a NaN for a NaN or a negative number, the operand for an
   // infinity or a zero
   wire [1:0] div_kind;
   wire div_nv, div_dz;
   generate
      if (!IEEE) begin : gen_no_specials
         // a nonzero number over zero is NaR too (with division by zero): no infinity kind
         wire div_nan = op_a_nan | op_b_nan | op_b_zero;
         assign div_kind = div_nan ? 2'b01 : op_a_zero ? 2'b11 : 2'b00;
         assign div_nv = op_a_zero & op_b_zero;
         assign div_dz = op_b_zero & ~op_a_zero & ~op_a_nan;
      end else begin : gen_ieee
         wire div_nan = op_a_nan | op_b_nan | (op_a_inf & op_b_inf) | (op_a_zero & op_b_zero);
         assign div_kind = div_nan ? 2'b01 : (op_a_zero | op_b_inf) ? 2'b11 :
                           (op_a_inf | op_b_zero) ? 2'b10 : 2'b00;
         assign div_nv = op_a_snan | op_b_snan | (op_a_inf & op_b_inf) | (op_a_zero & op_b_zero);
         assign div_dz = op_b_zero & ~op_a_zero & ~op_a_nan & ~op_a_inf;
      end
   endgenerate
   // set in the generate block below, by the operation
   wire [2:0] special;
   wire nv, dz, sign_i;

   // Normalized significands, so that subnormal operands keep full precision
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
   wire [MAN_W-1:0] a_n = op_a_man << a_lz;
   wire [MAN_W-1:0] b_n = op_b_man << b_lz;

   // the quotient's exponent, less one (as norm reads the result)
   wire [EXP_W+1:0] div_exp = {2'd0, op_a_exp} - {2'd0, op_b_exp} + (BIAS - 1) - a_lz + b_lz;
   wire [EXP_W+1:0] exponent;

   // the division's initial residual, w[0] = a/8 (units of 2**-FR)
   function [FR:0] div_w0_f(input [MAN_W-1:0] a);
      div_w0_f = {{(FR + 1 - MAN_W) {1'b0}}, a} << (FR - MAN_W - 2);
   endfunction

   // The recurrence
   // ws, q, qm and dig are loaded in the branch below, by the operation
   reg  [FR:0] ws;  // residual, sum word
   reg  [FR:3] wc_hi;  // residual, carry word: bits 2 and 1 are always 0
   reg  wc0;
   reg  [MAN_W-1:0] d_man;  // the divisor's significand: d = d_man 2**-MAN_W
   // Q and Q - 4**-j; the last digit has weight 2**-(FR-1). Q's bit FR (weight 1) only the
   // root reaches: the quotient a/(4b) is below 1/2, so without SQRT Q has no bit FR (QM keeps
   // it, for -1 modulo 2**(FR+1))
   localparam Q_W = SQRT ? FR : FR - 1;
   reg  [Q_W:1] q;
   reg  [FR:1] qm;
   reg  [N-1:0] dig;  // one-hot: the digit computed, in bits 2k+2 and 2k+1 of Q
   reg  busy;
   reg  done;

   // the estimate of 4 w in units of 1/64; the table's constants are even, so its half is
   // compared with the halved constants: digit 2 from 25 + 3 r, 1 from 8 + r, 0 from
   // -9 - r, -1 from -26 - 3 r, -2 below, r the row (below, by the operation)
   wire [8:0] y = ws[FR-:9] + wc_hi[FR-:9];
   wire signed [7:0] yh = y[8:1];
   wire q_pos, q_neg, q_two;

   // the multiple of the divisor, subtracted: -s D is the inverted multiple plus one (the
   // carry-in) for a positive digit
   wire [FR:0] t;
   wire [MAN_W+3:0] man;
   // the final residual's sign, and whether it is nonzero (the sticky bit)
   wire w_neg;
   // the final Q (or QM): below 1, so bit FR is 0
   wire [FR-1:1] q_final;
   wire w_nz;
   wire [MAN_W+3:0] div_man;

   // the digit into Q and QM on the fly: Q gets s (s > 0), QM's 4 + s (s < 0), or keeps
   // its bits (0); QM gets Q's s - 1 (s > 0), its own 3 + s (s < 0), or 3 (0)
   wire [1:0] vq = q_pos ? (q_two ? 2'd2 : 2'd1) : q_neg ? (q_two ? 2'd2 : 2'd3) : 2'd0;
   wire [1:0] vqm = q_pos ? {1'b0, q_two} : q_neg ? (q_two ? 2'd1 : 2'd2) : 2'd3;
   wire [FR-1:1] q_dig, qm_dig;
   genvar k;
   generate
      for (k = 0; k < N; k = k + 1) begin : gen_dig
         assign q_dig[2*k+2:2*k+1] = dig[k] ? vq : 2'd0;
         assign qm_dig[2*k+2:2*k+1] = dig[k] ? vqm : 2'd0;
      end
   endgenerate

   // the next residual (its sum word), Q and QM
   wire [FR:0] ws_next = {ws[FR-2:0], 2'b00} ^ {wc_hi[FR-2:3], 2'b00, wc0, 2'b00} ^ t;
   wire [Q_W:1] q_next;  // set below, by SQRT
   wire [FR:1] qm_next;  // set below, by SQRT

   generate
      if (SQRT) begin : gen_sqrt
      // S3, the root of x (in [1/4, 1)) to 6 fraction bits: round(64 sqrt((xi + 1/2) / 512)),
      // xi = x's 9 top fraction bits (128 to 511); the error is at most (2/3) 4**-3
      function [6:0] s3_of(input [8:0] xi);
         begin
            if (xi <= 9'd131) s3_of = 7'd32;
            else if (xi <= 9'd139) s3_of = 7'd33;
            else if (xi <= 9'd148) s3_of = 7'd34;
            else if (xi <= 9'd157) s3_of = 7'd35;
            else if (xi <= 9'd166) s3_of = 7'd36;
            else if (xi <= 9'd175) s3_of = 7'd37;
            else if (xi <= 9'd184) s3_of = 7'd38;
            else if (xi <= 9'd194) s3_of = 7'd39;
            else if (xi <= 9'd204) s3_of = 7'd40;
            else if (xi <= 9'd214) s3_of = 7'd41;
            else if (xi <= 9'd225) s3_of = 7'd42;
            else if (xi <= 9'd236) s3_of = 7'd43;
            else if (xi <= 9'd247) s3_of = 7'd44;
            else if (xi <= 9'd258) s3_of = 7'd45;
            else if (xi <= 9'd269) s3_of = 7'd46;
            else if (xi <= 9'd281) s3_of = 7'd47;
            else if (xi <= 9'd293) s3_of = 7'd48;
            else if (xi <= 9'd305) s3_of = 7'd49;
            else if (xi <= 9'd318) s3_of = 7'd50;
            else if (xi <= 9'd331) s3_of = 7'd51;
            else if (xi <= 9'd344) s3_of = 7'd52;
            else if (xi <= 9'd357) s3_of = 7'd53;
            else if (xi <= 9'd370) s3_of = 7'd54;
            else if (xi <= 9'd384) s3_of = 7'd55;
            else if (xi <= 9'd398) s3_of = 7'd56;
            else if (xi <= 9'd412) s3_of = 7'd57;
            else if (xi <= 9'd427) s3_of = 7'd58;
            else if (xi <= 9'd442) s3_of = 7'd59;
            else if (xi <= 9'd457) s3_of = 7'd60;
            else if (xi <= 9'd472) s3_of = 7'd61;
            else if (xi <= 9'd487) s3_of = 7'd62;
            else if (xi <= 9'd503) s3_of = 7'd63;
            else s3_of = 7'd64;
         end
      endfunction

         reg sq_reg;

         wire sqrt_nan = op_a_nan | (op_a_sign & ~op_a_zero);
         // the root's kind for a number neither a NaN, negative, nor a zero (an infinity
         // gives an infinity), and its invalid operation for a signaling NaN
         wire sqrt_inf;
         wire sqrt_nv_snan;
         if (!IEEE) begin : gen_no_specials_sqrt
            assign sqrt_inf = 1'b0;
            assign sqrt_nv_snan = 1'b0;
         end else begin : gen_ieee_sqrt
            assign sqrt_inf = op_a_inf;
            assign sqrt_nv_snan = op_a_snan;
         end
         wire [1:0] sqrt_kind = sqrt_nan ? 2'b01 : op_a_zero ? 2'b11 : {sqrt_inf, 1'b0};
         assign special = sqrt ? {sqrt_kind, op_a_sign} : {div_kind, op_a_sign ^ op_b_sign};
         assign nv = sqrt ? sqrt_nv_snan | (op_a_sign & ~op_a_zero & ~op_a_nan) : div_nv;
         assign dz = ~sqrt & div_dz;
         assign sign_i = ~sqrt & (op_a_sign ^ op_b_sign);

         // the root's exponent, less one: the operand's unbiased exponent E halved (down);
         // e2 = E + 2 BIAS, whose parity is E's
         wire [EXP_W:0] e2 = {1'b0, op_a_exp} - a_lz + BIAS;
         assign exponent = sqrt ? {2'd0, e2[EXP_W:1]} - 1'b1 : div_exp;

         // x = a/4 (E even) or a/2 (odd), in [1/4, 1); S[3] from its 9 top fraction bits;
         // w[3] = 32 x - S[3]**2 / 2 (S[3] = s3 / 64), modulo 2**(FR+1)
         wire [8:0] xi = e2[0] ? a_n[MAN_W-1-:9] : {1'b0, a_n[MAN_W-1-:8]};
         wire [6:0] s3 = s3_of(xi);
         // Q and QM: S[3] and S[3] - 4**-3, or 0 and -1 (bit FR alone, modulo 2**(FR+1));
         // the first digit: j = 3 for the root, j = 0 for the quotient
         always @(posedge clk, posedge rst) begin
            if (rst) begin
               sq_reg <= 1'b0;
               ws     <= {(FR + 1) {1'b0}};
               q      <= {FR{1'b0}};
               qm     <= {FR{1'b0}};
               dig    <= {N{1'b0}};
            end else if (valid_i) begin
               sq_reg <= sqrt;
               ws     <= sqrt ? ({{(FR + 1 - MAN_W) {1'b0}}, a_n} << (FR - MAN_W + 4 + e2[0])) -
                  (({{(FR - 6) {1'b0}}, s3} * {{(FR - 6) {1'b0}}, s3}) << (FR - 7)) : div_w0_f(a_n);
               q      <= sqrt ? {s3, {(FR - 7) {1'b0}}} : {FR{1'b0}};
               qm     <= sqrt ? {s3 - 1'b1, {(FR - 7) {1'b0}}} : {1'b1, {(FR - 1) {1'b0}}};
               dig    <= sqrt ? {3'b000, 1'b1, {(N - 4) {1'b0}}} : {1'b1, {(N - 1) {1'b0}}};
            end else if (busy) begin
               ws  <= ws_next;
               q   <= q_next;
               qm  <= qm_next;
               dig <= dig >> 1;
            end
         end

         // the row: the divisor's 3 bits after its leading one, or 8 for S >= 1
         wire [3:0] row = ~sq_reg ? {1'b0, d_man[MAN_W-2-:3]} : q[FR] ? 4'd8 : {1'b0, q[FR-2-:3]};
         assign q_pos = yh >= $signed({4'd0, row}) + 8'sd8;
         assign q_neg = yh < -8'sd9 - $signed({4'd0, row});
         assign q_two = (yh >= 8'sd25 + 8'sd3 * $signed({4'd0, row})) |
                        (yh < -8'sd26 - 8'sd3 * $signed({4'd0, row}));

         // the root's multiple: S[j] + s 4**-(j+1) / 2 appends to Q (s > 0) or to QM (s < 0)
         // the bits 1 (s = 1), 10 (2), 111 (-1) or 110 (-2), from bit 2k (4**-(j+1) / 2), for
         // the root's digit slots k (N - 4 down to 0)
         wire [FR-7:0] pat;
         genvar i;
         for (i = 0; i <= FR - 7; i = i + 1) begin : gen_pat
            if (i == FR - 7) begin : gen_top
               // FR - 7 = 2 (N - 4) + 2: only the top bit of slot N - 4's 111 or 110
               assign pat[i] = dig[i/2-1] & q_neg;
            end else if (i == 0) begin : gen_zero
               assign pat[i] = dig[0] & ~q_two;
            end else if (i % 2 == 0) begin : gen_even
               assign pat[i] = (dig[i/2] & ~q_two) | (dig[i/2-1] & q_neg);
            end else begin : gen_odd
               assign pat[i] = dig[i/2] & (q_two | q_neg);
            end
         end
         // below 1 (S[j] >= 1 takes no positive digit, as x < 1), so FR bits
         wire [FR-1:0] dv = ~sq_reg ? {d_man, {(FR - MAN_W) {1'b0}}} : {q_pos ? q[FR-1:1] : qm[FR-1:1], 1'b0} |
            {6'd0, pat};
         wire [FR:0] qd = q_two ? {dv, 1'b0} : (q_pos | q_neg) ? {1'b0, dv} : {(FR + 1) {1'b0}};
         assign t = q_pos ? ~qd : qd;

         // the root (in [1/2, 1)) from 2**-1, and its bits below the result
         wire [MAN_W+3:0] sq_man = {q_final[FR-1-:MAN_W+3], (|q_final[FR-MAN_W-4:1]) | w_nz};
         assign man = sq_reg ? sq_man : div_man;
      end else begin : gen_div
         // the divisor d = d_man 2**-MAN_W (units of 2**-FR)
         function [FR:0] div_d_f(input [MAN_W-1:0] dm);
            div_d_f = {1'b0, dm, {(FR - MAN_W) {1'b0}}};
         endfunction
         assign special = {div_kind, op_a_sign ^ op_b_sign};
         assign nv = div_nv;
         assign dz = div_dz;
         assign sign_i = op_a_sign ^ op_b_sign;
         assign exponent = div_exp;
         // Q and QM: 0 and -1 (bit FR alone, modulo 2**(FR+1))
         always @(posedge clk, posedge rst) begin
            if (rst) begin
               ws  <= {(FR + 1) {1'b0}};
               q   <= {Q_W{1'b0}};
               qm  <= {FR{1'b0}};
               dig <= {N{1'b0}};
            end else if (valid_i) begin
               ws  <= div_w0_f(a_n);
               q   <= {Q_W{1'b0}};
               qm  <= {1'b1, {(FR - 1) {1'b0}}};
               dig <= {1'b1, {(N - 1) {1'b0}}};
            end else if (busy) begin
               ws  <= ws_next;
               q   <= q_next;
               qm  <= qm_next;
               dig <= dig >> 1;
            end
         end
         wire [2:0] row = d_man[MAN_W-2-:3];
         assign q_pos = yh >= $signed({5'd0, row}) + 8'sd8;
         assign q_neg = yh < -8'sd9 - $signed({5'd0, row});
         assign q_two = (yh >= 8'sd25 + 8'sd3 * $signed({5'd0, row})) |
                        (yh < -8'sd26 - 8'sd3 * $signed({5'd0, row}));
         assign t = q_pos ? ~(q_two ? div_d_f(d_man) << 1 : div_d_f(d_man)) :
                    (q_two ? div_d_f(d_man) << 1 : q_neg ? div_d_f(d_man) : {(FR + 1) {1'b0}});
         assign man = div_man;
      end
   endgenerate

   always @(posedge clk, posedge rst) begin
      if (rst) begin
         wc_hi  <= {(FR - 2) {1'b0}};
         wc0    <= 1'b0;
         d_man  <= {MAN_W{1'b0}};
         busy   <= 1'b0;
         done   <= 1'b0;
      end else if (valid_i) begin
         wc_hi  <= {(FR - 2) {1'b0}};
         wc0    <= 1'b0;
         d_man  <= b_n;
         busy   <= 1'b1;
         done   <= 1'b0;
      end else begin
         if (busy) begin
            // the carries: their two low bits are 0, as those of 4 w are
            wc_hi <= (ws[FR-3:0] & {wc_hi[FR-3:3], 2'b00, wc0}) |
                     (ws[FR-3:0] & t[FR-1:2]) | ({wc_hi[FR-3:3], 2'b00, wc0} & t[FR-1:2]);
            wc0 <= q_pos;
            busy <= ~dig[0];
         end
         done <= busy & dig[0];
      end
   end

   // Sign, exponent, special result and exceptions, captured with valid_i
   reg [EXP_W+1:0] exp_reg;
   reg sign_reg, nv_reg, dz_reg;
   reg [2:0] special_reg;
   always @(posedge clk, posedge rst) begin
      if (rst) begin
         exp_reg     <= {(EXP_W + 2) {1'b0}};
         sign_reg    <= 1'b0;
         special_reg <= 3'd0;
         nv_reg      <= 1'b0;
         dz_reg      <= 1'b0;
      end else if (valid_i) begin
         exp_reg     <= exponent;
         sign_reg    <= sign_i;
         special_reg <= special;
         nv_reg      <= nv;
         dz_reg      <= dz;
      end
   end

   // The result: QM for a negative final residual, and the sticky bit
   generate
      if (SQRT) begin : gen_w_sqrt
         assign qm_next = (q_pos ? q : qm) | {1'b0, qm_dig};
         assign q_next = (q_neg ? qm : q) | {1'b0, q_dig};
         wire [FR:0] w_final = ws + {wc_hi, 2'b00, wc0};
         assign w_neg = w_final[FR];
         assign w_nz = |w_final;
      end else begin : gen_w_div
         assign qm_next = (q_pos ? {1'b0, q} : qm) | {1'b0, qm_dig};
         assign q_next = (q_neg ? qm[FR-1:1] : q) | q_dig;
         // the division's residual is a multiple of 8 units (w[0] = a/8 and the multiples
         // of d have no lower bits), so the words' low bits, ws[2:0] and {0, 0, wc0}, add to
         // 0 or 8: ws[2:0] is 0 with wc0 0, 7 with wc0 1, and the carry into bit 3 is wc0
         wire [FR:3] w_hi = ws[FR:3] + wc_hi + {{(FR - 3) {1'b0}}, wc0};
         assign w_neg = w_hi[FR];
         assign w_nz = |w_hi;
      end
   endgenerate
   assign q_final = w_neg ? qm[FR-1:1] : q[FR-1:1];
   // the quotient (a / (4 b)) from 2**-2; its bits below the result, when there are any
   generate
      if (FR - MAN_W - 5 >= 1) begin : gen_div_low
         assign div_man = {q_final[FR-2-:MAN_W+3], (|q_final[FR-MAN_W-5:1]) | w_nz};
      end else begin : gen_div_exact
         assign div_man = {q_final[FR-2-:MAN_W+3], w_nz};
      end
   endgenerate
   reg res_valid;
   always @(posedge clk, posedge rst) begin
      if (rst) begin
         res_sign    <= 1'b0;
         res_exp     <= {(EXP_W + 2) {1'b0}};
         res_man     <= {(MAN_W + 4) {1'b0}};
         res_special <= 3'd0;
         res_nv      <= 1'b0;
         res_dz      <= 1'b0;
         res_valid   <= 1'b0;
      end else begin
         if (done) begin
            res_sign    <= sign_reg;
            res_exp     <= exp_reg;
            res_man     <= man;
            res_special <= special_reg;
            res_nv      <= nv_reg;
            res_dz      <= dz_reg;
         end
         res_valid <= done & ~valid_i;
      end
   end

   assign valid_o = res_valid & ~valid_i;

endmodule
