// Variant F_bits_of_array_type: control: $bits(unpacked_array[0]) used outside a cast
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
  localparam int LP_W = $bits(w_arr[0]);
  always_comb begin : p_chain
    w_arr[0] = i_a;
    for (int idx = 1; idx < 4; idx++)
      w_arr[idx] = LP_W'(w_arr[idx - 1] ^ i_b);
  end
  assign o_comb = w_arr[3];
  always_ff @(posedge clk or negedge rst_n) begin : p_ff
    if (!rst_n) reg_y <= '0;
    else        reg_y <= w_arr[3];
  end
  assign o_reg = reg_y;
endmodule
