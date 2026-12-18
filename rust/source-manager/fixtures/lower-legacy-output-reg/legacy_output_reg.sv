module legacy_output_reg(y, clk, a);
  input clk;
  input wire [3:0] a;
  output reg [3:0] y;
  always_ff @(posedge clk) y <= a;
  p: assert property (@(posedge clk) a == y);
endmodule
