module top #(parameter int W = 5) (input logic clk, input logic [W-1:0] a);
  logic [W-1:0] words [0:2];
  logic [W-1:0] matrix [3:2][0:2];
  logic [1:0][W-1:0] cube [2][3][2];
  localparam int TOTAL = $bits(matrix);
  localparam int ROW = $bits(matrix[2]);
  localparam int CELL = $bits(matrix[3][1]);
  localparam int INDEXED = $bits(matrix[1 + 1][(W - 2) % 3]);
  logic [1:0] check_rows;
  for (genvar g = 2; g < 4; g++) begin : rows
    assign check_rows[g-2] = $bits(matrix[g]) == 3*W && $bits(matrix[g][1]) == W &&
      $bits(matrix[5-g][g-2]) == W;
  end
  always_comb begin
    for (int i = 0; i < 3; i++) begin
      words[i] = a;
      matrix[2][i] = $bits(matrix[2][i])'(a);
      matrix[3][i] = a;
    end
  end
  p_widths: assert property (@(posedge clk)
    INDEXED == W && $bits(words[a[0] ? 1 : 2]) == W &&
    $bits(matrix[2 + a[0]][(a >> 1) & 1][W-1]) == 1 &&
    $bits(words) == 3*W && TOTAL == 6*W && ROW == 3*W && CELL == W &&
    $bits(matrix[2][0][1]) == 1 && $bits(matrix[2][1][3:1]) == 3 &&
    $bits(cube) == 24*W && $bits(cube[0]) == 12*W && $bits(cube[0][1]) == 4*W &&
    $bits(cube[0][1][0]) == 2*W && $bits(cube[0][1][0][1]) == W &&
    (&check_rows) && matrix[2][1] == a && words[2] == a);
endmodule
