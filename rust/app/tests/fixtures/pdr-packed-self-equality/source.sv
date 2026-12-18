module pdr_packed_self_equality(input logic clk, output logic [3:0] q);
  always_ff @(posedge clk) q <= q;
  p_safe: assert property (@(posedge clk) q == q);
endmodule
