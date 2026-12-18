module cover_implication(input logic clk, a, b, c);
  c_overlapped: cover property (@(posedge clk) a |-> b);
  c_nonoverlapped: cover property (@(posedge clk) a |=> b);
  c_antecedent_delay: cover property (@(posedge clk) a ##1 b |-> c);
  c_consequent_range: cover property (@(posedge clk) a |=> ##[1:2] b);
  c_leading_delay: cover property (@(posedge clk) ##1 a |-> b);
  c_repetition: cover property (@(posedge clk) a[*1:2] |=> b[*2]);
endmodule
