module pdr_packed_bitwise_equality(input logic clk, output logic [3:0] q, output logic [3:0] r);
  always_ff @(posedge clk) begin
    q <= (q & 4'b1100) | 4'b0010;
    r <= (r | 4'b0010) & 4'b1110;
  end
  p_safe: assert property (@(posedge clk) q == r);
endmodule
