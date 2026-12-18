module direct_pdr(input logic clk, input logic d, output logic q);
  always_ff @(posedge clk) q <= q;
  p_safe: assert property (@(posedge clk) 1'b1);
endmodule
