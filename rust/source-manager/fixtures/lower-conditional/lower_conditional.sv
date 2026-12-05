module lower_conditional(input logic clk, input logic sel, input logic a, input logic b, input logic c, output logic y, output logic z);
  assign y = sel ? a : b;
  assign z = sel ? (a & b) : c;
endmodule