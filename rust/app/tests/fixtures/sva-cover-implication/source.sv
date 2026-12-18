module cover_implication(input logic clk);
  logic q;
  always_ff @(posedge clk) q <= 1'b1;

  shifted: cover property (@(posedge clk) !q |=> q);
  ranged: cover property (@(posedge clk) !q |-> ##[1:3] q);
  two_windows: cover property (@(posedge clk) !q ##[1:2] q |=> ##[1:2] q);
  same_sample: cover property (@(posedge clk) !q |-> !q);
  inactive: cover property (@(posedge clk) 1'b0 |-> 1'b1);
  impossible: cover property (@(posedge clk) q |=> !q);
endmodule
