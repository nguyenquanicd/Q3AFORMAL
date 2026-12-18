module direct_relational(input logic clk, output logic q, output logic safe);
  always_ff @(posedge clk) q <= q;
  assign safe = 1'b1;
  p_safe: assert property (@(posedge clk) safe < 2'b10);
endmodule
