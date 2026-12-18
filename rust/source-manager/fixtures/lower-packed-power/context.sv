module packed_power(input logic clk, input logic [3:0] base, input logic [2:0] exponent);
  p_context: assert property (@(posedge clk) (base ** exponent) != 16'h0024);
endmodule
