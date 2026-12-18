module static_select #(parameter int START = 1)(
    input logic clk, input logic [5:0] data,
    output logic bit_o, output logic [2:0] slice_o
);
    localparam int LAST = START + 2;
    assign bit_o = data[START + 1];
    assign slice_o = data[LAST:START];
    p_agreement: assert property (@(posedge clk) data != 6'b111111 || (slice_o == 3'b111 && bit_o));
    p_fails: assert property (@(posedge clk) bit_o);
endmodule
