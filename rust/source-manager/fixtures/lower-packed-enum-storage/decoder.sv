module decoder(input logic clk, output logic busy_o);
  typedef enum logic [1:0] { IDLE, BUSY } command_t;
  command_t mode;
  command_t forwarded;
  assign mode = BUSY;
  assign forwarded = mode;
  assign busy_o = forwarded == BUSY;
  p_busy: assert property (@(posedge clk) busy_o);
endmodule
