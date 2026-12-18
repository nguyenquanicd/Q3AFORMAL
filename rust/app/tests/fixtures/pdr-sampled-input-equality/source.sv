module pdr_sampled_input_equality(input logic clk, input logic [2:0] data,
                                  output logic [2:0] q, output logic [2:0] r);
  always_ff @(posedge clk) begin
    q <= data;
    r <= data;
  end
  p_safe: assert property (@(posedge clk) q == r);
endmodule
