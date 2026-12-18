module fixed_sequences(input logic clk, req, ack, launch);
  p_chain_fail: assert property (@(posedge clk) (req) ##1 ack |=> ##2 1'b0 ##0 ack);
  p_chain_safe: assert property (@(posedge clk) req ##1 ack |-> ##2 1'b1 ##0 1'b1);
  p_standalone: assert property (@(posedge clk) ##2 ack);
  p_repeat: assert property (@(posedge clk) (req)[*3]);
  p_repeat_chain: assert property (@(posedge clk) req[*2] ##1 ack |=> ##1 req[*3]);
  p_unit_fail: assert property (@(posedge clk) 1'b0[*1]);
  p_range_antecedent: assert property (@(posedge clk) req[*1:3] |=> 1'b0);
  p_range_consequent: assert property (@(posedge clk) req |-> 1'b1[*1:2] ##1 ack);
  p_range_merge: assert property (@(posedge clk) 1'b1[*1:2] ##1 1'b1[*1:2] ##1 1'b1);
  p_all_antecedent_lengths: assert property (@(posedge clk) launch ##0 req[*1:2] |=> ack);
endmodule
