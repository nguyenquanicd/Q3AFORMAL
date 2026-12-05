module direct_properties(input logic clk, input logic req, input logic ack);
p_req: assert property (@(posedge clk) req);
p_ack: assume property (@(posedge clk) ack);
p_valid: cover property (@(posedge clk) req && ack);
endmodule
