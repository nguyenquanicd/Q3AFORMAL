// Variant B_genvar_index: $bits(unpacked_array[genvar])  in a generate loop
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
  for (genvar g = 1; g < 4; g++) begin : gen_chain
    assign w_arr[g] = $bits(w_arr[g])'(w_arr[g - 1] ^ i_b);
  end
  assign o_comb = w_arr[3];
  always_ff @(posedge clk or negedge rst_n) begin : p_ff
    if (!rst_n) reg_y <= '0;
    else        reg_y <= w_arr[3];
  end
  assign o_reg = reg_y;
endmodule
