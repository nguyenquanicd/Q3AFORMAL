module dut(input logic clk, en, input logic [2:0] data,
           output logic [2:0] q, r);
  always_ff @(posedge clk) begin
    if (en) q <= q + data;
    if (en) r <= r + data;
  end
  p_safe: assert property (@(posedge clk) q == r);
endmodule
