module checked_leaf(input logic sample_clk, i, output logic o);
  wire copied;
  assign copied = i;
  assign o = copied;
  p_copy: assert property (@(posedge sample_clk) copied == i);
endmodule
