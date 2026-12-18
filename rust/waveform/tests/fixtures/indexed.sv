module indexed_sample (
    input logic clk,
    output logic toggle,
    output logic [69:0] wide_o
);
    assign toggle = 1'b1;
    assign wide_o = 70'h20000000000000003;
    p_fail: assert property (@(posedge clk) wide_o == 70'd0);
endmodule
