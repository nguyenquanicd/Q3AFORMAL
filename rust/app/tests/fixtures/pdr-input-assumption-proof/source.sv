module pdr_input_assumption_proof(input logic clk, en, output logic q, r);
  always_ff @(posedge clk) begin
    q <= en ? ~q : q;
    r <= r;
  end
  a_disabled: assume property (@(posedge clk) !en);
  p_safe: assert property (@(posedge clk) q == r);
endmodule
