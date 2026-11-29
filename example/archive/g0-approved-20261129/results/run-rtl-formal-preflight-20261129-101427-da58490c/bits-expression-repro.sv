module bits_expr(input logic [2:0] slot, output logic [2:0] tag);
  assign tag = $bits(tag)'(slot);
endmodule
