`include "leaf_defs.svh"
`include "list_defs.svh"
module shared_leaf(input logic req, output logic ack);
    assign ack = req ^ LEAF_ACK_XOR ^ FILELIST_ACK_XOR;
endmodule
