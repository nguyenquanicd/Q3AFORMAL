module direct_cover(input logic clk, input logic req);
p_req: cover property (@(posedge clk) req);
p_never: cover property (@(posedge clk) 1'b0);
endmodule
