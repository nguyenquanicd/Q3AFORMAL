module static_width #(parameter int W = 4, localparam int N = W + 1)
  (input logic clk, input logic [N-1:0] a, output logic [N-1:0] y);
  localparam integer L = N - 1;
  logic [L:0] intermediate;
  assign intermediate = a;
  assign y = intermediate;
  p_copy: assert property (@(posedge clk) y == a);
  p_zero: assert property (@(posedge clk) !y);
endmodule
