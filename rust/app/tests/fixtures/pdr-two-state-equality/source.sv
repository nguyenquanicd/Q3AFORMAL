module pdr_two_state_equality(input logic clk, output logic q, output logic r);
  always_ff @(posedge clk) begin
    q <= q;
    r <= r;
  end
  p_safe: assert property (@(posedge clk) q == r);
endmodule
