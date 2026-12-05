module lower_sync_reset(input logic clk, input logic rst_n, input logic d, output logic q);
  always_ff @(posedge clk) begin
    if (!rst_n) q <= 1'b0;
    else q <= d;
  end
endmodule
