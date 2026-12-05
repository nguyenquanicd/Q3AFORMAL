module lower_case(input logic clk, input logic sel, input logic a, input logic b, input logic c, output logic q);
  always_ff @(posedge clk) begin
    case (sel)
      1'b0: q <= a;
      1'b1: q <= b;
      default: q <= c;
    endcase
  end
endmodule
