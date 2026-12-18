module scalar_step(input logic clk, output logic q);
  always_ff @(posedge clk) q <= !q;
  p_q_stays_low: assert property (@(posedge clk) !q);
endmodule
