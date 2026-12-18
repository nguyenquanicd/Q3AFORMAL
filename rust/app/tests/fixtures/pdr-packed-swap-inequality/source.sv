module pdr_packed_swap_inequality(input logic clk, output logic [2:0] q, output logic [2:0] r);
  always_ff @(posedge clk) begin
    q <= r;
    r <= q;
  end
  p_safe: assert property (@(posedge clk) q != r);
endmodule
