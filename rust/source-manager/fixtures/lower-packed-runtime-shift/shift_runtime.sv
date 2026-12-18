module shift_runtime(input logic clk, input logic [2:0] a,
                     input logic [3:0] n, output logic [2:0] left_o,
                     output logic [2:0] right_o, output logic [2:0] left_arith_o,
                     output logic [2:0] right_arith_o);
  assign left_o = a << n;
  assign right_o = a >> n;
  assign left_arith_o = a <<< n;
  assign right_arith_o = a >>> n;
  p_zero: assert property (@(posedge clk) n != 4'd0 || left_o == a);
  p_left: assert property (@(posedge clk) a != 3'd5 || n != 4'd1 || left_o == 3'd2);
  p_right: assert property (@(posedge clk) a != 3'd5 || n != 4'd2 || right_o == 3'd1);
  p_left_arith: assert property (@(posedge clk) left_arith_o == left_o);
  p_right_arith: assert property (@(posedge clk) right_arith_o == right_o);
  p_overflow: assert property (@(posedge clk) n < 4'd3 || (left_o == 3'd0 && right_o == 3'd0));
  p_changes: assert property (@(posedge clk) left_o == a);
endmodule
