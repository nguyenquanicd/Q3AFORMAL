module pdr_counter_offset_inequality(input logic clk, output logic [3:0] q, output logic [3:0] r);
  always_ff @(posedge clk) begin
    q <= q - 4'd3;
    r <= (r + 4'd2) - 4'd5;
  end
  p_safe: assert property (@(posedge clk) q != r);
endmodule
