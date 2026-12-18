module checked_leaf(input logic sample_clk, i, output logic o);
  wire copied;
  assign copied = i;
  assign o = copied;
  p_hold: assert property (@(posedge sample_clk) i ##1 copied |=> o);
  p_later: assert property (@(posedge sample_clk) i |-> 1'b1 ##2 (copied == o));
  p_inactive: assert property (@(posedge sample_clk) 1'b0 |-> 1'b1 ##2 copied);
endmodule
