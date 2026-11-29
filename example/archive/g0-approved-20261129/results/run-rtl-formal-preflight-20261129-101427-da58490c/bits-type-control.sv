module bits_type(input logic [2:0] slot, output logic [2:0] tag);
  assign tag = $bits(logic [2:0])'(slot);
endmodule
