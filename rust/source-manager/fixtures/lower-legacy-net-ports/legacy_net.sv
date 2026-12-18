module legacy_net(y, clk, a);
  input clk;
  input wire [3:0] a;
  output [3:0] y;
  assign y = a;
  p: assert property (@(posedge clk) a == y);
endmodule
