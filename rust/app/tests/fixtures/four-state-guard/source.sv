module guarded(input logic clk, rst, req, ack);
  p_direct: assert property (@(posedge clk) disable iff (rst) ack);
  p_overlap: assert property (@(posedge clk) disable iff (!rst) req |-> ack);
endmodule
