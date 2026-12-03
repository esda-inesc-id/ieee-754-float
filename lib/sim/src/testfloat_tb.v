`timescale 1ns / 1ps

// Applies TestFloat vectors (a b result flags) from vectors.tv to one unit. Any NaN
// matches any NaN. With TF_FLAGS the unit's exception flags {NV, DZ, OF, UF, NX} must
// equal the vector's (TestFloat's order); without, only the result is compared. Failing
// vectors are written to fails.tv, with the unit's result (and flags) last.

// The run configuration (TF_DUT, TF_DATA_W, TF_EXP_W, TF_RND, TF_FUNCT, TF_1OP, TF_3OP,
// TF_FMA, TF_INT_RES, TF_FLAGS, TF_RESTART, TF_SQRT, TF_NO_B) comes from sim_config.vh,
// written by the make flow. TF_FUNCT drives the unit's funct (fpu, fcvt), TF_SQRT fdivsqrt's
// sqrt; TF_1OP is a one-operand operation (a conversion, a square root), TF_NO_B a unit
// without op_b, and TF_INT_RES an integer result, which no NaN matches. With TF_3OP a
// unit computes a*b + c as the stream a*b, c*1.0 (fmac), or with TF_FMA in one
// operation (ffma)
`include "sim_config.vh"

module testfloat_tb;

   parameter clk_per = 20;
   parameter MAX_CYCLES = 1000;
   localparam DATA_W = `TF_DATA_W;
   localparam EXP_W = `TF_EXP_W;
   localparam F_W = DATA_W - EXP_W - 1;
   // 1.0, the second factor of c in a*b + c*1.0
   localparam [DATA_W-1:0] ONE = {2'b00, {(EXP_W - 1) {1'b1}}, {F_W{1'b0}}};

   reg         clk = 0;
   reg         rst = 0;
   reg         valid_i = 0;
   // the mode under test with the operands, its complement while idle: the units
   // must sample it with valid_i
   localparam [2:0] RND = `TF_RND;
   reg        dummy = 0;
   wire [2:0] rnd_mode = (valid_i & ~dummy) ? RND : ~RND;
`ifdef TF_FUNCT
   // the operation, likewise, so a unit that samples funct at the wrong time fails
   localparam [1:0] FUNCT = `TF_FUNCT;
   wire [1:0] funct = valid_i ? FUNCT : ~FUNCT;
`endif
`ifdef TF_SQRT
   // fdivsqrt's operation, likewise; the abandoned dummy operation is the other one
   localparam SQ = `TF_SQRT;
   wire sqrt = (valid_i & ~dummy) ? SQ : ~SQ;
`endif
   wire        valid_o;
   reg  [DATA_W-1:0] op_a = 0;
   reg  [DATA_W-1:0] op_b = 0;
   reg  [DATA_W-1:0] op_c = 0;
   wire [DATA_W-1:0] res;
   wire [       4:0] res_flags;

   `TF_DUT #(
`ifdef DUT_AMD
      // the AMD-like configuration (ffma, fmac): subnormals flushed, the mode fixed
      .SUBNORMALS(0),
      .ROUNDING  (`TF_RND),
`endif
      .DATA_W(DATA_W),
      .EXP_W (EXP_W)
   ) dut (
      .clk    (clk),
      .rst    (rst),
      .valid_i(valid_i),
      .valid_o(valid_o),
      .rnd_mode(rnd_mode),
`ifdef TF_FUNCT
      .funct  (funct),
`endif
      .op_a   (op_a),
`ifndef TF_NO_B
      .op_b   (op_b),
`endif
`ifdef TF_SQRT
      .sqrt   (sqrt),
`endif
`ifdef TF_FMA
      .op_c   (op_c),
`endif
`ifdef TF_FLAGS
      .flags  (res_flags),
`endif
      .res    (res)
   );
`ifndef TF_FLAGS
   assign res_flags = 5'd0;
`endif

   function is_nan(input [DATA_W-1:0] x);
      is_nan = (&x[DATA_W-2-:EXP_W]) & (|x[F_W-1:0]);
   endfunction

   integer vec_fd, fail_fd, n_read, cycles;
   integer        vectors = 0;
   integer        fails = 0;
   reg     [DATA_W-1:0] expected;
   reg     [ 7:0] flags;
   reg [DATA_W-1:0] vec_a, vec_b, vec_c;

   task read_vector;
      begin
`ifdef TF_3OP
         n_read = $fscanf(vec_fd, "%h %h %h %h %h\n", vec_a, vec_b, vec_c, expected, flags) - 1;
`elsif TF_1OP
         n_read = $fscanf(vec_fd, "%h %h %h\n", vec_a, expected, flags) + 1;
`else
         n_read = $fscanf(vec_fd, "%h %h %h %h\n", vec_a, vec_b, expected, flags);
`endif
      end
   endtask

   initial begin
      vec_fd  = $fopen("vectors.tv", "r");
      fail_fd = $fopen("fails.tv", "w");
      if (vec_fd == 0) begin
         $display("TESTFLOAT ERROR: cannot open vectors.tv");
         $finish;
      end

      repeat (2) @(negedge clk);
      rst = 1;
      repeat (10) @(negedge clk);
      rst = 0;
      repeat (2) @(negedge clk);

      read_vector;
      while (n_read == 4) begin
`ifdef TF_RESTART
         // an iterative division: a one-cycle division in the complement mode, which
         // the real one abandons
         op_a    = vec_b;
         op_b    = vec_a;
         dummy   = 1;
         valid_i = 1;
         @(negedge clk);
         dummy = 0;
`endif
         op_a    = vec_a;
         op_b    = vec_b;
         op_c    = vec_c;
         valid_i = 1;
         @(negedge clk);
`ifdef TF_3OP
`ifndef TF_FMA
         // a*b + c*1.0
         op_a = vec_c;
         op_b = ONE;
         @(negedge clk);
`endif
`endif
         valid_i = 0;

         cycles  = 0;
         while (!valid_o && cycles < MAX_CYCLES) begin
            @(negedge clk);
            cycles = cycles + 1;
         end
         if (!valid_o) begin
            $display("TESTFLOAT ERROR: no valid_o after %0d cycles, a=%h b=%h", MAX_CYCLES, op_a,
                     op_b);
            $display("TESTFLOAT vectors=%0d fails=timeout", vectors);
            $finish;
         end

         vectors = vectors + 1;
`ifdef TF_INT_RES
         if (res !== expected
`else
         if (!(res === expected || (is_nan(res) === 1'b1 && is_nan(expected)))
`endif
`ifdef TF_FLAGS
             || res_flags !== flags[4:0]
`endif
             ) begin
            fails = fails + 1;
`ifdef TF_3OP
            $fdisplay(fail_fd, "%h %h %h %h %h %h %h", vec_a, vec_b, vec_c, expected, flags, res,
                      res_flags);
`else
            $fdisplay(fail_fd, "%h %h %h %h %h %h", vec_a, vec_b, expected, flags, res, res_flags);
`endif
         end

         while (valid_o) @(negedge clk);

         read_vector;
      end

      $fclose(vec_fd);
      $fclose(fail_fd);
      $display("TESTFLOAT vectors=%0d fails=%0d", vectors, fails);
      $finish;
   end

   always #(clk_per / 2) clk = ~clk;

endmodule
