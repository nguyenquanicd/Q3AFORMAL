// Wrapper: DUT plus one checker. The property is a trivial functional check
// (three XORs with i_b equal one XOR), so every variant must PROVE.
module chk (
  input logic        clk,
  input logic        rst_n,
  input logic [31:0] i_a,
  input logic [31:0] i_b,
  input logic [31:0] o_comb
);
  p_xor: assert property (@(posedge clk) disable iff (!rst_n) o_comb == (i_a ^ i_b));
endmodule

module top (
  input logic        clk,
  input logic        rst_n,
  input logic [31:0] i_a,
  input logic [31:0] i_b
);
  logic [31:0] o_comb, o_reg;
  dut u_dut (.clk(clk), .rst_n(rst_n), .i_a(i_a), .i_b(i_b), .o_comb(o_comb), .o_reg(o_reg));
  chk u_chk (.clk(clk), .rst_n(rst_n), .i_a(i_a), .i_b(i_b), .o_comb(o_comb));
endmodule
