module startup_reset(
  input logic clk, rst_n, clear,
  input logic [1:0] data,
  output logic [1:0] q, remembered
);
  wire [1:0] prefix_data;
  assign prefix_data = data ^ 2'b10;
  always_ff @(posedge clk) begin
    if (!rst_n) q <= 2'b00;
    else q <= q + 2'b01;
    if (clear) remembered <= prefix_data;
    else remembered <= remembered;
  end
  p_zero: assert property (@(posedge clk) q == 2'b00);
  p_symbolic: assert property (@(posedge clk) remembered == 2'b00);
  p_cover: cover property (@(posedge clk) q == 2'b00);
endmodule
