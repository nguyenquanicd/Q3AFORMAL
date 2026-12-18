module history_leaf(input logic sample_clk, d, e, output logic y);
  assign y = d;
  a_signal: assume property (@(posedge sample_clk) d);
  a_delayed: assume property (@(posedge sample_clk) $past(d, 1) |=> $past(e, 2));
endmodule
