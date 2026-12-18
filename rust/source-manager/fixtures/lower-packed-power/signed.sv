module packed_power(input logic clk, input logic [3:0] base,
                   input logic signed [2:0] exponent, output logic [3:0] result);
  assign result = base ** exponent;
  p: assert property (@(posedge clk) result == base);
endmodule
