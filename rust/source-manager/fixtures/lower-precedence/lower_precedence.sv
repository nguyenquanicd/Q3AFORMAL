module lower_precedence(input logic clk, input logic a, input logic b, input logic c, output logic y, output logic z, output logic w);
  assign y = a | b & c;
  assign z = (a | b) & c;
  assign w = a ^ b;
endmodule
