module pdr_casez_state_priority(input logic clk, output logic [1:0] state_q);
  always_ff @(posedge clk) begin
    casez (state_q)
      2'b0?: state_q <= (state_q == 2'd0) ? 2'd1 : 2'd2;
      2'b?1: state_q <= 2'd3;
      default: state_q <= 2'd0;
    endcase
  end
  p_safe: assert property (@(posedge clk) state_q != 2'd3);
  p_bad: assert property (@(posedge clk) state_q != 2'd2);
  p_reached: cover property (@(posedge clk) state_q == 2'd2);
  p_initial: cover property (@(posedge clk) state_q == 2'd0);
  p_unreachable: cover property (@(posedge clk) state_q == 2'd3);
  p_out_of_range: cover property (@(posedge clk) state_q > 2'd2);
endmodule
