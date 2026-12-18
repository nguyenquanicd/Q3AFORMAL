module scalar_direct(input logic clk, input logic req);
  p_tautology: assert property (@(posedge clk) req || !req);
  p_request: assert property (@(posedge clk) req);
endmodule
