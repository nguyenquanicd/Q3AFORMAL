module child(input logic clk,d,e, output logic x);
  assign x=d;
  p_one: assert property (@(posedge clk) $past(d,1) == d);
  p_mixed: assert property (@(posedge clk) $past(d,1) == $past(e,2));
  p_two: assert property (@(posedge clk) $past(d,2) == d);
  p_two_e: assert property (@(posedge clk) $past(e,2) == e);
  p_same: assert property (@(posedge clk) $past(d,2) == e);
endmodule
