module vector_arithmetic_assert(input logic clk, output logic [7:0] q);
  always_ff @(posedge clk) q <= (q + 8'h01) ^ 8'h02;
  p_q_zero: assert property (@(posedge clk) q == 8'h00);
endmodule
