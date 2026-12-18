module lower_vector_multiply (
  input logic clk,
  input logic [2:0] a,
  input logic [2:0] b,
  output logic [2:0] p
);
  assign p = a * b;
  p_matches_product: assert property (@(posedge clk) p == a * b);
  p_is_zero: assert property (@(posedge clk) p == 3'b000);
endmodule
