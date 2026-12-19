module live_example(input logic clk, request, grant, output logic pending, reply);
    assign reply = (pending || request) && grant;
    always_ff @(posedge clk) pending <= (pending || request) && !grant;
    // A reply is guaranteed when grant is high infinitely often.
    p_reply: assert property (@(posedge clk) request |-> s_eventually reply);
endmodule
