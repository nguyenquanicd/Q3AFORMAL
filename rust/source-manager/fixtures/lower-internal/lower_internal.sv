module lower_internal(input logic clk, input logic sel, input logic a, input logic b, input logic c, output logic y, output logic z);
  logic n0;
  logic n1;
  assign n0 = sel & a;
  assign n1 = n0 | b;
  assign y = n1 ^ c;
  assign z = ~(sel ? a : b);
endmodule
