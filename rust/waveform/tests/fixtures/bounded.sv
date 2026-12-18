module waveform_sample(input logic clk, input logic [4:2] data_i, output logic [4:2] data_o);
    logic __q3a_sampling;
    assign __q3a_sampling = 1'b1;
    waveform_child u_data(.data_i(data_i), .data_o(data_o));
    p_fail: assert property (@(posedge clk) data_o == 3'b000);
endmodule

module waveform_child(input logic [4:2] data_i, output logic [4:2] data_o);
    logic [4:2] staged;
    assign staged = data_i ^ 3'b001;
    assign data_o = staged;
endmodule
