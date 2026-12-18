module sync_reset_step(input logic clk, input logic d, output logic q);
  logic rst_n;
  assign rst_n = 1'b0;

  always_ff @(posedge clk) begin
    if (!rst_n) q <= 1'b0;
    else q <= d;
  end

  p_reset_keeps_q_zero: assert property (@(posedge clk) !q);
endmodule
