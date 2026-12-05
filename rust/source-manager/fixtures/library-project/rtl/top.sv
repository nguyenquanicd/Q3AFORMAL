module library_top(input logic req, output logic ack);
    library_leaf u_leaf (.req(req), .ack(ack));
endmodule
