module middle(input logic clk,d,e, output logic x);
  child inner(.clk(clk),.d(d),.e(e),.x(x));
  p_mid: assert property (@(posedge clk) $past(d,1) == d);
endmodule
module dut(input logic clk, a,b, output logic y,z);
  middle first(.clk(clk), .d(a), .e(b), .x(y));
  child second(.clk(clk), .d(a), .e(b), .x(z));
  p_top: assert property (@(posedge clk) $past(a,2) == a);
endmodule
