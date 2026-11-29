
module bits_expression #(parameter logic [31:0] WIDTH = 3)
    (input logic clk, input logic [WIDTH-1:0] value, output logic [WIDTH-1:0] casted);
    logic [WIDTH-1:0] packed_value;
    assign packed_value = value;
    assign casted = $bits(packed_value)'(value);
    p_identity: assert property (@(posedge clk) casted == value);
endmodule
