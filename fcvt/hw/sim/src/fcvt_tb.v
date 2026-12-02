`timescale 1ns / 1ps

// VCD comes from sim_config.vh, written by the make flow
`include "sim_config.vh"

// A few binary32 conversions, one per cycle; the TestFloat runs check the unit
module fcvt_tb;

   parameter clk_per = 20;

   reg         clk = 0;
   reg         rst = 0;
   reg         valid_i = 0;
   wire        valid_o;
   reg  [ 1:0] funct = 0;
   reg  [31:0] op_a = 0;
   wire [31:0] res;
   wire [ 4:0] flags;

   fcvt #(
      .DATA_W(32),
      .EXP_W (8),
      .INT_W (32)
   ) fcvt0 (
      .clk     (clk),
      .rst     (rst),
      .valid_i (valid_i),
      .valid_o (valid_o),
      .rnd_mode(3'd0),
      .funct   (funct),
      .op_a    (op_a),
      .res     (res),
      .flags   (flags)
   );

   task apply(input [1:0] f, input [31:0] a);
      begin
         funct   = f;
         op_a    = a;
         valid_i = 1;
         #clk_per;
      end
   endtask

   initial begin
`ifdef VCD
      $dumpfile("fcvt.vcd");
      $dumpvars();
`endif
      #(clk_per + 1);
      rst = 1;
      #(10 * clk_per);
      rst = 0;
      #clk_per;
      apply(2'd0, 32'd7);  // 7 to 7.0
      apply(2'd0, -32'sd3);  // -3 to -3.0
      apply(2'd2, 32'h40200000);  // 2.5 to 2 (ties to even), inexact
      apply(2'd3, 32'hbf800000);  // -1.0 to unsigned: 0, invalid
      valid_i = 0;
      #(5 * clk_per) $finish;
   end

   always @(negedge clk) if (valid_o) $display("fcvt: %h flags %b", res, flags);

   always #(clk_per / 2) clk = ~clk;

endmodule
