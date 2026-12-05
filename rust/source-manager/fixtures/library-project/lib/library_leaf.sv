`include "library_defs.svh"
module library_leaf(input logic req, output logic ack);
    assign ack = req ^ LIB_ACK_XOR;
endmodule
