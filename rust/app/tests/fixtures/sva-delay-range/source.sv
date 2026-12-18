module delay_range(input logic clk, launch, req, ack);
  p_short: assert property (@(posedge clk) launch ##[1:3] req |=> ack);
  p_rhs: assert property (@(posedge clk) launch |-> ##[1:3] ack);
  p_standalone: assert property (@(posedge clk) ##[1:3] ack);
  p_gap_merge: assert property (@(posedge clk) launch ##[0:1] req[*1:2] ##[1:2] 1'b1 |-> 1'b1);
  p_equal: assert property (@(posedge clk) 1'b1 ##[0:0] 1'b1);
endmodule
