module pdr_state_invariant(input logic clk, output logic q);
  always_ff @(posedge clk) q <= q;
  p_safe: assert property (@(posedge clk) !q);
endmodule
