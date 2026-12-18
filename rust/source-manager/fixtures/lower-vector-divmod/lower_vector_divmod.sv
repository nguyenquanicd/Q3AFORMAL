module lower_vector_divmod (
  input logic clk,
  input logic [2:0] a,
  input logic [2:0] b,
  output logic [2:0] q,
  output logic [2:0] r
);
  assign q = a / b;
  assign r = a % b;
  q_matches_quotient: assert property (@(posedge clk) q == a / b);
  r_matches_remainder: assert property (@(posedge clk) r == a % b);
  q_nonzero_matches_quotient: assert property (@(posedge clk) (b != 3'b000) ? (q == a / b) : 1'b1);
  r_nonzero_matches_remainder: assert property (@(posedge clk) (b != 3'b000) ? (r == a % b) : 1'b1);
endmodule
