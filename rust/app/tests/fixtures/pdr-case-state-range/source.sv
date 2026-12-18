module pdr_case_state_range(input logic clk, output logic [1:0] state_q);
  always_ff @(posedge clk) begin
    case (state_q)
      2'd0: state_q <= 2'd1;
      2'd1: state_q <= 2'd2;
      2'd2: state_q <= 2'd0;
      default: state_q <= 2'd0;
    endcase
  end
  p_safe: assert property (@(posedge clk) state_q <= 2'd2);
endmodule
