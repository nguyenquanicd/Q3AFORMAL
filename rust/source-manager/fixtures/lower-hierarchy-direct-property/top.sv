module dut(input logic clk, a, output logic y);
  buf_leaf u_a(.i(a), .o(y));
  p_h: assert property (@(posedge clk) y == a);
endmodule
