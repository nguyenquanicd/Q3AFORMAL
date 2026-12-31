// Variant C_constant_index: $bits(unpacked_array[constant])
module dut (
  input  logic        clk,
  input  logic        rst_n,
  input  logic [31:0] i_a,
  input  logic [31:0] i_b,
  output logic [31:0] o_comb,
  output logic [31:0] o_reg
);
  logic [31:0] w_arr [0:3];   // unpacked array of packed 32-bit words
  logic [31:0] reg_y;
  assign w_arr[0] = i_a;
  assign w_arr[1] = $bits(w_arr[1])'(w_arr[0] ^ i_b);
  assign w_arr[2] = $bits(w_arr[2])'(w_arr[1] ^ i_b);
  assign w_arr[3] = $bits(w_arr[3])'(w_arr[2] ^ i_b);
  assign o_comb = w_arr[3];
  always_ff @(posedge clk or negedge rst_n) begin : p_ff
    if (!rst_n) reg_y <= '0;
    else        reg_y <= w_arr[3];
  end
  assign o_reg = reg_y;
endmodule
