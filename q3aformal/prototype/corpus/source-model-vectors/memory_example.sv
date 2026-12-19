module memory_example(
    input logic clk, read_enable, write_enable,
    input logic [1:0] read_address, write_address, write_data,
    output logic [1:0] read_data
);
    logic [1:0] words [3:0];
    always_ff @(posedge clk) begin
        if (read_enable) read_data <= words[read_address];
        if (write_enable) words[write_address] <= write_data;
    end
    // The output keeps its value after a cycle without a read.
    p_hold: assert property (@(posedge clk) (!read_enable) |=> (read_data == $past(read_data)));
endmodule
