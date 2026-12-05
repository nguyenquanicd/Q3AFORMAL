module lower_state(input logic clk, input logic d, input logic e, output logic y, output logic z);
  logic q0;
  logic q1;
  always_ff @(posedge clk) begin
    q0 <= q0 ^ d;
    q1 <= q0 & e;
  end
  assign y = q0;
  assign z = q1;
endmodule
