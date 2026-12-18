module legacy_inherited(y, clk, a, en);
  input clk, en;
  input wire [3:0] a;
  output y;
  reg [3:0] y;
  always_ff @(posedge clk) if (en) y <= a;
  p: assert property (@(posedge clk) a == y);
endmodule
