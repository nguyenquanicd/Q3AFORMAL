module history_imp(input logic clk, a, b);
  p_ante: assert property (@(posedge clk) $past(a, 2) |-> b);
  p_cons: assert property (@(posedge clk) a |=> $past(b, 1));
  p_both: assert property (@(posedge clk) $past(a, 1) |-> $past(b, 2));
  p_delayed: assert property (@(posedge clk) a ##1 $past(a, 2) |-> 1'b1 ##2 $past(b, 2));
  p_proven: assert property (@(posedge clk) $past(a, 1) |=> $past(a, 2));
  p_sequence: assert property (@(posedge clk) 1'b1 ##2 ($past(a, 2) == b));
endmodule
