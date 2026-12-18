module pdr_enabled_counter_equality(
  input logic clk, rst_n, en,
  output logic [2:0] q, r
);
  always_ff @(posedge clk) begin
    q <= !rst_n ? 3'b000 : (en ? q + 3'b001 : q);
    r <= !rst_n ? 3'b000 : (en ? r - 3'b111 : r);
  end
  p_safe: assert property (@(posedge clk) q == r);
endmodule
