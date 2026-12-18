module temporal_cover(input logic clk, req, ack);
    c_fixed: cover property (@(posedge clk) req ##2 ack);
    c_range: cover property (@(posedge clk) req ##[1:3] ack);
    c_repeat: cover property (@(posedge clk) req[*2:3] ##1 ack);
    c_leading: cover property (@(posedge clk) ##[1:3] ack);
endmodule
