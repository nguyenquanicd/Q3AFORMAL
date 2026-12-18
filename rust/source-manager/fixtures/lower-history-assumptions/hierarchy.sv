module history_hierarchy(input logic clk, a, b, output logic y);
  history_leaf env_i(.sample_clk(clk), .d(a), .e(b), .y(y));
  p_link: assert property (@(posedge clk) $past(a, 1) |=> $past(b, 2));
endmodule
