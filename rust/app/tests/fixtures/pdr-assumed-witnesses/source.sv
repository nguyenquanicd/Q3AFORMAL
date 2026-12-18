module pdr_assumed_witnesses(input logic clk, en, output logic q, r);
  always_ff @(posedge clk) begin
    q <= en ? q : ~q;
    r <= r;
  end
  a_disabled: assume property (@(posedge clk) !en);
  p_bad: assert property (@(posedge clk) q == r);
  p_hit: cover property (@(posedge clk) q != r);
endmodule
