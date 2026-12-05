module lower_enable_hold(input logic clk, input logic en, input logic d, output logic q);
  always_ff @(posedge clk) begin
    if (en) q <= d;
  end
endmodule
