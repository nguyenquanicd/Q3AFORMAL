module temporal_cover(input logic clk);
  logic q;
  always_ff @(posedge clk) q <= 1'b1;
  fixed_hit: cover property (@(posedge clk) !q ##2 q);
  ranged_hit: cover property (@(posedge clk) !q ##[1:3] q);
  ranged_late_attempt: cover property (@(posedge clk) q ##[2:3] q);
  impossible: cover property (@(posedge clk) q ##[1:3] !q);
  same_sample: cover property (@(posedge clk) q ##0 q);
endmodule
