`include "leaf_defs.svh"
`include "list_defs.svh"
module shared_leaf(input logic req, output logic ack);
    logic lib_ack;
    library_leaf u_library_leaf(.req(req), .ack(lib_ack));
    assign ack = lib_ack ^ LEAF_ACK_XOR ^ FILELIST_ACK_XOR;
endmodule
