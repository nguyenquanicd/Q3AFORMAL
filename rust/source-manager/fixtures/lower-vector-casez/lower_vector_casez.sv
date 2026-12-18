module lower_vector_casez (
  input logic clk,
  input logic [3:0] sel,
  input logic [7:0] a,
  input logic [7:0] b,
  input logic [7:0] c,
  input logic [7:0] d,
  output logic [7:0] q
);
  always_ff @(posedge clk) begin
    casez (sel)
      4'b10??: q <= a;
      4'b0z01: q <= b;
      4'o0?: q <= c;
      4'hc: q <= d;
      default: q <= q;
    endcase
  end
  a_q_self_equality: assert property (@(posedge clk) q == q);
endmodule
