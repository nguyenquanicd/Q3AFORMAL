module single_statement(input logic clk, input logic a, output logic q);
  always_ff @(posedge clk) q <= a;
  a_q_identity: assert property (@(posedge clk) q == q);
endmodule
