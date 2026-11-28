module sd_protocol_probe #(parameter bit FAST_TEST = 0)(
    input logic clk, rstn, sdcmdin, rstart, rresume,
    input logic [3:0] sddat, input logic [31:0] rsector,
    input logic [22:0] rsector_num);
    logic sdclk, sdcmdout, sdcmdoe, rsuspend, rresume_ack, rbusy, rdone, outen;
    logic [1:0] card_type;
    logic [3:0] card_stat, previous_card_stat;
    logic [31:0] outaddr;
    logic [7:0] outbyte;
    sd_reader #(.SIMULATION(FAST_TEST), .CLK_DIV(FAST_TEST ? 5'd1 : 5'd2))
        dut(.clk(clk), .rstn(rstn), .sdclk(sdclk), .sdcmdin(sdcmdin),
        .sdcmdout(sdcmdout), .sdcmdoe(sdcmdoe), .sddat(sddat),
        .card_type(card_type), .card_stat(card_stat), .rstart(rstart),
        .rsector(rsector), .rsector_num(rsector_num), .rsuspend(rsuspend),
        .rresume(rresume), .rresume_ack(rresume_ack), .rbusy(rbusy), .rdone(rdone),
        .outen(outen), .outaddr(outaddr), .outbyte(outbyte));

    always_ff @(posedge clk) previous_card_stat <= card_stat;

    localparam logic [3:0] CMD0 = 4'h0, CMD55_APP_INIT = 4'h2, ACMD41 = 4'h3,
        CMD2 = 4'h4, CMD55_APP_WIDTH = 4'h7, ACMD6 = 4'h8, CMD6 = 4'h9,
        CMD16 = 4'ha, READ_READY = 4'hb, READ_RESPONSE = 4'hc,
        DATA = 4'hd, STOP_COMMAND = 4'he, STOP_WAIT = 4'hf;

    function automatic logic legal_init(input logic [3:0] prior, current_state);
        if (current_state == prior) return 1'b1;
        case (prior)
            ACMD41: return current_state == CMD2 || current_state == CMD55_APP_INIT;
            ACMD6: return current_state == CMD6 || current_state == CMD55_APP_WIDTH;
            default: return current_state == prior + 4'd1;
        endcase
    endfunction

    function automatic logic legal_read(input logic [3:0] prior, current_state);
        if (current_state == prior) return 1'b1;
        case (prior)
            READ_READY: return current_state == READ_RESPONSE;
            READ_RESPONSE: return current_state == DATA;
            DATA: return current_state == READ_RESPONSE || current_state == STOP_COMMAND;
            STOP_COMMAND: return current_state == STOP_WAIT;
            STOP_WAIT: return current_state == READ_READY;
            default: return 1'b0;
        endcase
    endfunction

    logic init_transition_is_legal;
    assign init_transition_is_legal = legal_init(previous_card_stat, card_stat);
    p_init_order: assert property (@(posedge clk)
        !$past(rstn) || previous_card_stat > CMD16 || init_transition_is_legal);
    logic read_transition_is_legal;
    assign read_transition_is_legal = legal_read(previous_card_stat, card_stat);
    p_read_order: assert property (@(posedge clk)
        !$past(rstn) || previous_card_stat < READ_READY || read_transition_is_legal);
    p_wait_request: assert property (@(posedge clk)
        rstn && card_stat == READ_READY && !rstart |=> card_stat == READ_READY);
    p_done_state: assert property (@(posedge clk) !rdone || card_stat == STOP_WAIT);
    p_negative_init: assert property (@(posedge clk)
        !$past(rstn) || previous_card_stat > CMD16 || card_stat == previous_card_stat);
endmodule
