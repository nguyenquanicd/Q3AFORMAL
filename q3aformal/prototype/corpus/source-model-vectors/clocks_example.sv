module clocks_example(
    input logic write_clk, read_clk, reset, toggle,
    output logic write_toggle, sync_first, sync_second
);
    always_ff @(posedge write_clk) begin
        if (reset) write_toggle <= 1'b0;
        else if (toggle) write_toggle <= !write_toggle;
    end
    always_ff @(posedge read_clk) begin
        sync_first <= write_toggle;
        sync_second <= sync_first;
    end
    // The second synchronizer stage follows the first by one read clock edge.
    p_safe: assert property (@(posedge read_clk) 1'b1 |=> (sync_second == $past(sync_first)));
    c_hit: cover property (@(posedge read_clk) sync_first && !sync_second);
endmodule
