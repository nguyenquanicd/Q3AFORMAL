module pdr_procedural_counter_equality(
  input logic clk, rst_n, en,
  output logic [2:0] q, r
);
  always_ff @(posedge clk) begin
    if (!rst_n) q <= 3'b000;
    else if (en) q <= q + 3'b001;
    if (!rst_n) r <= 3'b000;
    else if (en) r <= r - 3'b111;
  end
  p_safe: assert property (@(posedge clk) q == r);
endmodule
