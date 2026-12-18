module pdr_counter_wrap_equality(input logic clk, output logic [2:0] q, output logic [2:0] r);
  always_ff @(posedge clk) begin
    q <= q + 3'b001;
    r <= r - 3'b111;
  end
  p_safe: assert property (@(posedge clk) q == r);
endmodule
