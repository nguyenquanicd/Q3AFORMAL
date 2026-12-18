module history_direct(input logic clk, a);
  a_one: assume property (@(posedge clk) a);
  a_history_zero: assume property (@(posedge clk) !$past(a, 2));
  p_false: assert property (@(posedge clk) !a);
endmodule
