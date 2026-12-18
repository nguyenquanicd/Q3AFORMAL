module assumed_sequence(input logic clk, req, ack);
  logic q;
  always_ff @(posedge clk) q <= req;
  a_standalone: assume property (@(posedge clk) req ##1 ack);
  a_same_sample: assume property (@(posedge clk) req |-> ack);
  a_shift: assume property (@(posedge clk) req |=> ack);
  a_range: assume property (@(posedge clk) req |-> ##[1:3] ack);
  a_repeat: assume property (@(posedge clk) req[*1:2] |=> ack);
  a_leading: assume property (@(posedge clk) ##1 ack);
  p_ack: assert property (@(posedge clk) ack);
  c_q: cover property (@(posedge clk) !q |=> q);
endmodule
