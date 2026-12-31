// Control: test-mode clock mux of two clock ports.
module dut (input wire clk_a, input wire clk_b, input wire test, input wire rst_n, input wire d, output logic q);
  wire pclk = clk_b;
  wire clk  = test ? clk_b : clk_a;
  always_ff @(posedge clk or negedge rst_n) if (!rst_n) q <= 1'b0; else q <= d;
  logic d_q;
  always_ff @(posedge pclk) d_q <= d;
`ifdef YOSYS
  // Same check for Yosys/SymbiYosys, which does not parse the clocked concurrent form.
  logic pv = 1'b0;
  logic d_p;
  always @(posedge pclk) begin
    pv  <= 1'b1;
    d_p <= d;
    if (pv) a_delay_imm: assert (d_q == d_p);
  end
`else
  a_delay: assert property (@(posedge pclk) $past(1'b1) |-> (d_q == $past(d)));
`endif
endmodule
