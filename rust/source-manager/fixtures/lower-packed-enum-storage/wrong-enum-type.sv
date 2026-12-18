module decoder(input logic clk, output logic busy_o);
  typedef enum logic [1:0] { IDLE, BUSY } command_t;
  typedef enum logic [1:0] { FREE, OWNED } lock_t;
  command_t mode;
  lock_t lock_state;
  assign lock_state = OWNED;
  assign mode = lock_state;
  assign busy_o = mode == BUSY;
  p_busy: assert property (@(posedge clk) busy_o);
endmodule
