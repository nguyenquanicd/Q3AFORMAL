module shift_legacy(input logic clk, input logic [2:0] a,
                    input logic [3:0] n, output logic [2:0] result);
  assign result = a << n;
  p: assert property (@(posedge clk) result == a);
endmodule
