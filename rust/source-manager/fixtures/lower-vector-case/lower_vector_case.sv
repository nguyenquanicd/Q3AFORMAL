module lower_vector_case (
  input logic clk,
  input logic [1:0] sel,
  input logic [7:0] a,
  input logic [7:0] b,
  input logic [7:0] c,
  output logic [7:0] q
);
  always_ff @(posedge clk) begin
    case (sel)
      2'b00: q <= a;
      2'b01: q <= b;
      2'b10: q <= c;
      default: q <= q;
    endcase
  end
  a_q_self_equality: assert property (@(posedge clk) q == q);
endmodule