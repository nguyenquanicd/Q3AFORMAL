module decoder(input logic clk, input logic [1:0] command_i, output logic busy_o);
  typedef enum logic [1:0] { IDLE, BUSY, COMPLETE } command_t;
  command_t typed;
  assign typed = command_i;
  assign busy_o = typed == BUSY;
  p_busy: assert property (@(posedge clk) busy_o == (command_i == 2'b01));
endmodule
