// Async reset built from input ports only (mux of two port expressions).
module dut (input wire clk, input wire rst_a_n, input wire rst_b_n, input wire test, input wire d, output logic q);
  wire pclk = clk;
  wire rst_n = test ? (rst_a_n & rst_b_n) : rst_a_n;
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
