module source_root_top(input logic req, output logic ack);
    shared_leaf u_shared_leaf(.req(req), .ack(ack));
endmodule
