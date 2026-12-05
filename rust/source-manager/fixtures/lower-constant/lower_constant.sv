module lower_constant(input logic clk, input logic a, output logic y, output logic z);
  assign y = a & 1'b1;
  assign z = 1'b0;
endmodule
