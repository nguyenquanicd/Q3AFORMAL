module sampled_example(input logic clk, reset, enable, output logic [3:0] count);
    always_ff @(posedge clk) begin
        if (reset) count <= 4'd0;
        else if (enable) count <= count + 4'd1;
    end
    // The counter is stable after a cycle without reset or enable.
    p_safe: assert property (@(posedge clk) (!reset && !enable) |=> $stable(count));
endmodule
