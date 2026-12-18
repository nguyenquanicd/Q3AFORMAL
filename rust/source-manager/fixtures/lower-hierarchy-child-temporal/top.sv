module dut(input logic clk, a, output logic y);
  checked_leaf check_a(.sample_clk(clk), .i(a), .o(y));
endmodule
