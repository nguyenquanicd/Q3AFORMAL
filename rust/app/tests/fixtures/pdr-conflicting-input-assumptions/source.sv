module pdr_conflicting_input_assumptions(input logic clk, en, output logic q, r);
  always_ff @(posedge clk) begin
    q <= en ? ~q : q;
    r <= r;
  end
  a_disabled: assume property (@(posedge clk) !en);
  a_enabled: assume property (@(posedge clk) en);
  p_safe: assert property (@(posedge clk) q == r);
endmodule
