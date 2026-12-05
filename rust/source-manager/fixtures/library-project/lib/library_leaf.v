module library_leaf(input bit req, output bit ack);
    assign ack = ~req;
endmodule
