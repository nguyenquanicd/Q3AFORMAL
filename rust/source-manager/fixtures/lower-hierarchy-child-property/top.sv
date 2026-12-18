module dut(input logic clk, a, b, output logic y, z);
  checked_leaf left(.sample_clk(clk), .i(a), .o(y));
  checked_leaf right(.sample_clk(clk), .i(b), .o(z));
  p_top: assert property (@(posedge clk) y == a);
endmodule
