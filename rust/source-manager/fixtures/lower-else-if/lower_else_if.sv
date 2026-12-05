module lower_else_if(input logic clk, input logic sel0, input logic sel1, input logic a, input logic b, input logic c, output logic q);
  always_ff @(posedge clk) begin
    if (sel0) q <= a;
    else if (sel1) q <= b;
    else q <= c;
  end
endmodule
