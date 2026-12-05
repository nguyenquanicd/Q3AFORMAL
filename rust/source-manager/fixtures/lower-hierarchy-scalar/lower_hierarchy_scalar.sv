module lower_hierarchy_leaf (
    input  logic a,
    input  logic b,
    output logic y
);
    assign y = a & b;
endmodule

module lower_hierarchy_middle (
    input  logic a,
    input  logic b,
    output logic y
);
    lower_hierarchy_leaf u_leaf (
        .a(a),
        .b(b),
        .y(y)
    );
endmodule

module lower_hierarchy_top (
    input  logic a,
    input  logic b,
    input  logic c,
    output logic y,
    output logic z
);
    lower_hierarchy_middle u_middle (
        .a(a),
        .b(b),
        .y(y)
    );
    lower_hierarchy_leaf u_direct (a, c, z);
endmodule

module lower_hierarchy_positional_top (
    input  logic a,
    input  logic b,
    output logic y
);
    lower_hierarchy_leaf u_leaf (a, b, y);
endmodule
