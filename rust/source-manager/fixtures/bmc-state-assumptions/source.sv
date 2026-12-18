module state_assumptions(input logic clk, req, output wire observed);
  logic q;
  always_ff @(posedge clk) q <= req;
  assign observed = q;

  a_state: assume property (@(posedge clk) q);
  a_wire: assume property (@(posedge clk) observed |=> q);
  p_req: assert property (@(posedge clk) req);
  c_seen: cover property (@(posedge clk) observed);
endmodule
