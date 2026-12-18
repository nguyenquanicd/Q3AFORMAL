module legacy_reset(y, clk, rst_n, a);
  input clk, rst_n;
  input [3:0] a;
  output [3:0] y;
  reg [3:0] y;
  always_ff @(posedge clk) begin
    if (!rst_n) y <= 4'b0;
    else y <= a;
  end
  p: assert property (@(posedge clk) a == y);
endmodule
