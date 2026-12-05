module lower_casez(input logic clk, input logic sel, input logic a, input logic b, input logic c, input logic d, output logic q);
  always_ff @(posedge clk) begin
    casez (sel)
      1'bz: q <= a;
      1'b?: q <= b;
      1'b0: q <= c;
      default: q <= d;
    endcase
  end
endmodule