module history_implication(input logic clk, a, b);
  a_one: assume property (@(posedge clk) a);
  a_zero: assume property (@(posedge clk) !b);
  a_history_link: assume property (@(posedge clk) $past(a, 1) |=> $past(b, 2));
  p_false: assert property (@(posedge clk) !a);
endmodule
