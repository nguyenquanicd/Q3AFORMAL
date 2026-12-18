module vector_state_assert(input logic clk, input logic [7:0] d, output logic [7:0] q);
  always_ff @(posedge clk) q <= d;
  p_q_matches_a5: assert property (@(posedge clk) q == 8'hA5);
endmodule
