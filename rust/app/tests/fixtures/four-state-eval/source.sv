module evaluated(input logic [1:0] a, b, input logic sel,
                 output logic [1:0] y, output logic exact, output logic logical_equal);
  wire [1:0] joined;
  assign y = sel ? joined : 2'bzx;
  assign joined = a | b;
  assign exact = a === b;
  assign logical_equal = a == b;
endmodule
