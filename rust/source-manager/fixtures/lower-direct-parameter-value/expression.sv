module direct_parameter_value #(parameter int K = -3)
    (input logic clk, input logic [3:0] a, output logic [3:0] low_value,
     output logic [31:0] exact_value, output logic [35:0] wide_value);
    localparam integer P = K + 1;
    assign low_value = a + K;
    assign exact_value = P;
    assign wide_value = K;
    p_nonzero: assert property (@(posedge clk) wide_value != 36'd0);
endmodule
