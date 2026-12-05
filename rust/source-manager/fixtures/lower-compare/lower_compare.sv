module lower_compare(input logic clk, input logic a, input logic b, input logic c, input logic d, output logic y, output logic z);
  assign y = a == b && c;
  assign z = a || b < c & d;
endmodule