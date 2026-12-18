module dut(input logic clk, a, output logic y);
  buf_leaf u_a(.i(a), .o(y));
  p_hold: assert property (@(posedge clk) a ##1 a |=> y);
  p_later: assert property (@(posedge clk) a |-> 1'b1 ##2 (y == a));
  p_inactive: assert property (@(posedge clk) 1'b0 |-> 1'b1 ##2 y);
endmodule
