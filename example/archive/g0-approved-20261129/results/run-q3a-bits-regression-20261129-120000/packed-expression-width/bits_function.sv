
module bits_function #(parameter logic [31:0] WIDTH = 3)
    (input logic clk, input logic [WIDTH-1:0] value, output logic [WIDTH-1:0] casted);
    function automatic logic [WIDTH-1:0] cast_to_signal_width(input logic [WIDTH-1:0] data);
        logic [WIDTH-1:0] local_value;
        begin
            local_value = data;
            cast_to_signal_width = $bits(local_value)'(data);
        end
    endfunction
    assign casted = cast_to_signal_width(value);
    p_identity: assert property (@(posedge clk) casted == value);
endmodule
