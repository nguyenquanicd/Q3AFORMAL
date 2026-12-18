module pdr_variable_equality(input logic clk, output logic q);
  logic q_alias;
  always_ff @(posedge clk) q <= q;
  assign q_alias = q;
  p_safe: assert property (@(posedge clk) q == q_alias);
endmodule
