module lower_vector_state(
  input logic clk,
  input logic select,
  input logic enable,
  input logic [7:0] a,
  input logic [0:7] b,
  input logic [7:0] c,
  output logic [7:0] q
);
  always_ff @(posedge clk) begin
    if (enable)
      case (select)
        1'b0: q <= a;
        1'b1: q <= b;
        default: q <= c;
      endcase
  end
endmodule