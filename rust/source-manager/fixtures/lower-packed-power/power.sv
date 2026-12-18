module packed_power(input logic clk, input logic [3:0] base,
                   input logic [2:0] exponent, output logic [3:0] result,
                   output logic [3:0] square);
  assign result = base ** exponent;
  assign square = base ** 2'd2;
  p_zero: assert property (@(posedge clk) exponent != 3'd0 || result == 4'd1);
  p_wrap: assert property (@(posedge clk) base != 4'd3 || exponent != 3'd3 || result == 4'd11);
  p_square: assert property (@(posedge clk) square == (base * base));
  p_false: assert property (@(posedge clk) result == base);
endmodule
