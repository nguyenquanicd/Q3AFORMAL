// Variant A_procedural_loop_index: $bits(unpacked_array[loop_var])  inside always_comb for-loop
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
  always_comb begin : p_chain
    w_arr[0] = i_a;
    for (int idx = 1; idx < 4; idx++)
      w_arr[idx] = $bits(w_arr[idx])'(w_arr[idx - 1] ^ i_b);
  end
  assign o_comb = w_arr[3];
  always_ff @(posedge clk or negedge rst_n) begin : p_ff
    if (!rst_n) reg_y <= '0;
    else        reg_y <= w_arr[3];
  end
  assign o_reg = reg_y;
endmodule
