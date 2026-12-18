module assumed_input(input logic clk, req, ack);
  logic q;
  always_ff @(posedge clk) q <= req;
  a_req: assume property (@(posedge clk) req);
  a_ack: assume property (@(posedge clk) !ack);
  p_ack: assert property (@(posedge clk) !ack);
  c_q: cover property (@(posedge clk) !q |=> q);
endmodule
