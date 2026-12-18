module history_feasible(input logic clk, a, b);
  a_one: assume property (@(posedge clk) a);
  a_history_link: assume property (@(posedge clk) $past(a, 1) |=> $past(b, 2));
  p_link: assert property (@(posedge clk) $past(a, 1) |=> $past(b, 2));
  c_allowed: cover property (@(posedge clk) b ##2 a);
  c_excluded: cover property (@(posedge clk) !b ##2 a);
  c_direct: cover property (@(posedge clk) $past(a, 2));
  c_implication: cover property (@(posedge clk) $past(a, 1) |=> $past(b, 2));
  c_sequence: cover property (@(posedge clk) 1'b1 ##2 $past(b, 2));
endmodule
