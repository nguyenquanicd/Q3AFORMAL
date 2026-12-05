module vector_pass_leaf (
    input  logic [3:0] leaf_in,
    output logic [3:0] leaf_out
);
    assign leaf_out = leaf_in;
endmodule

module vector_pass_mid (
    input  logic [3:0] mid_in,
    output logic [3:0] mid_out
);
    logic [3:0] mid_wire;

    vector_pass_leaf u_leaf (
        .leaf_in  (mid_in),
        .leaf_out (mid_wire)
    );

    assign mid_out = mid_wire;
endmodule

module vector_pass_top (
    input  logic [3:0] top_in,
    output logic [3:0] top_out
);
    vector_pass_mid u_mid (
        .mid_in  (top_in),
        .mid_out (top_out)
    );
endmodule
