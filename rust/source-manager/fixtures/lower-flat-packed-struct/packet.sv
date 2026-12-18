module flat_packet(input logic clk, input logic [2:0] payload_i, input logic flag_i,
                   output logic [2:0] payload_o, output logic flag_o);
  typedef struct packed {
    logic [2:0] payload;
    logic flag;
  } packet_t;
  packet_t word;
  assign word = {payload_i, flag_i};
  assign payload_o = word.payload;
  assign flag_o = word.flag;
  p_payload: assert property (@(posedge clk) payload_o == payload_i);
  p_flag: assert property (@(posedge clk) flag_o == flag_i);
endmodule
