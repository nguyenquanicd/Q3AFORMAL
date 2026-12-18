module pdr_width_compare(input logic clk, input logic [1:0] a, output logic q);
  always_ff @(posedge clk) q <= q;
  p_safe: assert property (@(posedge clk) ({1'b0, a} == a));
endmodule
