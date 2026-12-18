module pdr_input_protocol_witnesses(
  input logic clk, en, ready,
  input logic [2:0] level,
  output logic q, r
);
  always_ff @(posedge clk) begin
    q <= en ? ~q : q;
    r <= r;
  end
  a_authorization: assume property (@(posedge clk) en || (ready && (level >= 3'd4)));
  a_capacity: assume property (@(posedge clk) level < 3'd4);
  p_bad: assert property (@(posedge clk) q == r);
  p_hit: cover property (@(posedge clk) q != r);
endmodule
