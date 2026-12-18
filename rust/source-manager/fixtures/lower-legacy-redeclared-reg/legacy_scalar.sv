module legacy_scalar(y, clk, a);
  input clk, a;
  output y;
  reg y;
  always_ff @(posedge clk) y <= a;
  p: assert property (@(posedge clk) a == y);
endmodule
