module pdr_two_state_inequality(input logic clk, output logic q, output logic r);
  always_ff @(posedge clk) begin
    q <= q;
    r <= r;
  end
  p_safe: assert property (@(posedge clk) r != q);
  p_bad: assert property (@(posedge clk) r == q);
endmodule
