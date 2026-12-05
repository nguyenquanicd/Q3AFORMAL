module lower_vector_copy(input logic clk, input logic [3:0] data, output logic [3:0] q);
  always_ff @(posedge clk) begin
    q <= data;
  end
endmodule