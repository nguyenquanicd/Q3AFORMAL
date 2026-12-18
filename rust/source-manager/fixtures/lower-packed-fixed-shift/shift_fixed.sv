module shift_fixed(input logic clk, input logic [3:0] a,
                   output logic [3:0] left_o, output logic [3:0] right_o,
                   output logic [3:0] unsigned_arith_o, output logic [3:0] overflow_o);
  assign left_o = a << 1;
  assign right_o = a >> 3'd2;
  assign unsigned_arith_o = a >>> 2'd1;
  assign overflow_o = a << 6'd45;
  p_left: assert property (@(posedge clk) a != 4'd9 || left_o == 4'd2);
  p_right: assert property (@(posedge clk) a != 4'd9 || right_o == 4'd2);
  p_unsigned_arith: assert property (@(posedge clk) a != 4'd9 || unsigned_arith_o == 4'd4);
  p_overflow: assert property (@(posedge clk) overflow_o == 4'b0000);
  p_shift_changes: assert property (@(posedge clk) left_o == a);
endmodule
