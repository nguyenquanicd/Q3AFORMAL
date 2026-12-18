module pdr_modulo_counter_equality(
  input logic clk, flush, en,
  output logic [2:0] q, r
);
  always_ff @(posedge clk) begin
    if (flush || (en && (q == 3'd5))) q <= 3'd0;
    else if (en) q <= q + 3'd1;
    if (flush || (en && (r >= 3'd5))) r <= 3'd0;
    else if (en) r <= r + 3'd1;
  end
  p_safe: assert property (@(posedge clk) q == r);
endmodule
