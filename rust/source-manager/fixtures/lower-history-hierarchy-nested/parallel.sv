module middle(input logic clk,d,e, output logic x);
  child inner(.clk(clk),.d(d),.e(e),.x(x));
  p_mid: assert property (@(posedge clk) $past(d,1) == d);
endmodule
module dut(input logic clk, a,b, output logic y,z,w);
  child leaf(.clk(clk), .d(a), .e(b), .x(y));
  middle first(.clk(clk), .d(a), .e(b), .x(z));
  middle second(.clk(clk), .d(b), .e(a), .x(w));
  p_top: assert property (@(posedge clk) $past(a,3) == a);
endmodule
