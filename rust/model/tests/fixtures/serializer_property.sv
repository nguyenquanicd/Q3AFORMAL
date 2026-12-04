module serializer_property(input logic clk, input logic a, input logic b);
    p_basic: assert property (@(posedge clk) a |-> b);
endmodule
