module dut(input logic clk, a,b, output logic y,z);
  child first(.clk(clk), .d(a), .e(b), .x(y));
  child second(.clk(clk), .d(a), .e(b), .x(z));
  p_top: assert property (@(posedge clk) $past(a, 2) == a);
endmodule
