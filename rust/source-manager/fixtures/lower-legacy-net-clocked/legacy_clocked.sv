module legacy_clocked(y, clk, a);
  input clk;
  input wire [3:0] a;
  output [3:0] y;
  logic [3:0] q;
  always_ff @(posedge clk) q <= a;
  assign y = q;
  p: assert property (@(posedge clk) a == y);
endmodule
