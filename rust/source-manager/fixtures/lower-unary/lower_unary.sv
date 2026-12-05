module lower_unary(input logic clk, input logic a, input logic b, output logic y, output logic z);
  assign y = !a;
  assign z = ~(a ^ b);
endmodule