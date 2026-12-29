// Test-mode clock mux whose functional input is the inverse of a clock port.
module dut (input wire clk_a, input wire clk_b, input wire test, input wire rst_n, input wire d, output logic qn);
  wire pclk = clk_b;
  wire clk_a_n = ~clk_a;
  wire clkn    = test ? clk_b : clk_a_n;
  always_ff @(posedge clkn or negedge rst_n) if (!rst_n) qn <= 1'b0; else qn <= d;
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
