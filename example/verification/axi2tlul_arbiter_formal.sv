// Arbitration reference for the standalone, unmodified DUT arbiter.
module axi2tlul_arbiter_formal #(

  parameter logic [31:0] PARA_ADDR_W = 32,

  parameter logic [31:0] PARA_DATA_W = 32,

  parameter logic [31:0] PARA_TL_SRC_W = 8,

  parameter logic [31:0] PARA_TL_AUSER_W = 18,

  parameter logic [31:0] PARA_NUM_RD = 16,

  parameter logic [31:0] PARA_NUM_WR = 16,

  parameter logic [31:0] PARA_ARB_MODE = 0,

  parameter logic [31:0] PARA_ARB_LIMIT = 0,
  localparam logic [31:0] LPARA_STRB_W = PARA_DATA_W / 8,
  localparam logic [31:0] LPARA_SIZE_W = $clog2($clog2(PARA_DATA_W / 8) + 1),
  localparam logic [31:0] LPARA_RD_IDX_W = $clog2(PARA_NUM_RD),
  localparam logic [31:0] LPARA_WR_IDX_W = $clog2(PARA_NUM_WR)

) (

  input  wire                        i_clk_main,
  input  wire                        i_rst_n_main,

  input  wire                        i_rd_valid,
  output logic                       o_rd_gnt,
  input  wire  [PARA_ADDR_W-1:0]     i_rd_addr,
  input  wire  [LPARA_SIZE_W-1:0]    i_rd_size,
  input  wire  [LPARA_STRB_W-1:0]    i_rd_mask,
  input  wire                        i_rd_instr,
  input  wire  [LPARA_RD_IDX_W-1:0]  i_rd_slot,

  input  wire                        i_wr_valid,
  output logic                       o_wr_gnt,
  input  wire  [2:0]                 i_wr_opcode,
  input  wire  [PARA_ADDR_W-1:0]     i_wr_addr,
  input  wire  [LPARA_SIZE_W-1:0]    i_wr_size,
  input  wire  [LPARA_STRB_W-1:0]    i_wr_mask,
  input  wire  [PARA_DATA_W-1:0]     i_wr_data,
  input  wire                        i_wr_instr,
  input  wire  [LPARA_WR_IDX_W-1:0]  i_wr_slot,

  output logic                       o_tl_a_valid,
  input  wire                        i_tl_a_ready,
  output logic [2:0]                 o_tl_a_opcode,
  output logic [2:0]                 o_tl_a_param,
  output logic [LPARA_SIZE_W-1:0]    o_tl_a_size,
  output logic [PARA_TL_SRC_W-1:0]   o_tl_a_src,
  output logic [PARA_ADDR_W-1:0]     o_tl_a_addr,
  output logic [LPARA_STRB_W-1:0]    o_tl_a_mask,
  output logic [PARA_DATA_W-1:0]     o_tl_a_data,
  output logic [PARA_TL_AUSER_W-1:0] o_tl_a_user
);

    m_vlsit_axi2tlul_arb #(
        .PARA_ADDR_W(PARA_ADDR_W),
        .PARA_DATA_W(PARA_DATA_W),
        .PARA_TL_SRC_W(PARA_TL_SRC_W),
        .PARA_TL_AUSER_W(PARA_TL_AUSER_W),
        .PARA_NUM_RD(PARA_NUM_RD),
        .PARA_NUM_WR(PARA_NUM_WR),
        .PARA_ARB_MODE(PARA_ARB_MODE),
        .PARA_ARB_LIMIT(PARA_ARB_LIMIT)
    ) dut (
        .i_clk_main(i_clk_main),
        .i_rst_n_main(i_rst_n_main),
        .i_rd_valid(i_rd_valid),
        .o_rd_gnt(o_rd_gnt),
        .i_rd_addr(i_rd_addr),
        .i_rd_size(i_rd_size),
        .i_rd_mask(i_rd_mask),
        .i_rd_instr(i_rd_instr),
        .i_rd_slot(i_rd_slot),
        .i_wr_valid(i_wr_valid),
        .o_wr_gnt(o_wr_gnt),
        .i_wr_opcode(i_wr_opcode),
        .i_wr_addr(i_wr_addr),
        .i_wr_size(i_wr_size),
        .i_wr_mask(i_wr_mask),
        .i_wr_data(i_wr_data),
        .i_wr_instr(i_wr_instr),
        .i_wr_slot(i_wr_slot),
        .o_tl_a_valid(o_tl_a_valid),
        .i_tl_a_ready(i_tl_a_ready),
        .o_tl_a_opcode(o_tl_a_opcode),
        .o_tl_a_param(o_tl_a_param),
        .o_tl_a_size(o_tl_a_size),
        .o_tl_a_src(o_tl_a_src),
        .o_tl_a_addr(o_tl_a_addr),
        .o_tl_a_mask(o_tl_a_mask),
        .o_tl_a_data(o_tl_a_data),
        .o_tl_a_user(o_tl_a_user)
    );

    // Reference state advances from expected grants. No DUT grant, pointer
    // or arbitration counter feeds the reference decisions.
    logic ref_a_valid, ref_last_was_read, ref_granted, ref_previous_tie_read;
    logic [7:0] ref_preferred_ties;
    wire ref_available, ref_tie, ref_read_wins_tie, ref_read, ref_write, ref_preferred_grant;
    assign ref_available = !ref_a_valid || i_tl_a_ready;
    assign ref_tie = ref_available && i_rd_valid && i_wr_valid;
    assign ref_read_wins_tie =
        (PARA_ARB_MODE == 0) ? !ref_last_was_read :
        (PARA_ARB_MODE == 1) ?
            (PARA_ARB_LIMIT == 0 || ref_preferred_ties < PARA_ARB_LIMIT) :
            (PARA_ARB_LIMIT != 0 && ref_preferred_ties == PARA_ARB_LIMIT);
    assign ref_read = ref_available && i_rd_valid && (!i_wr_valid || ref_read_wins_tie);
    assign ref_write = ref_available && i_wr_valid && (!i_rd_valid || !ref_read_wins_tie);
    assign ref_preferred_grant = (PARA_ARB_MODE == 1) ? ref_read : ref_write;

    always_ff @(posedge i_clk_main, negedge i_rst_n_main) begin
        if (!i_rst_n_main) begin
            ref_a_valid <= 1'b0;
            ref_last_was_read <= 1'b0;
            ref_granted <= 1'b0;
            ref_previous_tie_read <= 1'b0;
            ref_preferred_ties <= '0;
        end else begin
            ref_a_valid <= ref_read || ref_write || (ref_a_valid && !i_tl_a_ready);
            ref_previous_tie_read <= ref_tie && ref_read;
            if (ref_read || ref_write) begin
                ref_last_was_read <= ref_read;
                ref_granted <= 1'b1;
                if (PARA_ARB_MODE != 0 && PARA_ARB_LIMIT != 0) begin
                    if (!ref_preferred_grant) ref_preferred_ties <= '0;
                    else if (ref_tie) ref_preferred_ties <= ref_preferred_ties + 8'd1;
                end
            end
        end
    end

    as_arb_grant_policy: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
        o_rd_gnt == ref_read && o_wr_gnt == ref_write && o_tl_a_valid == ref_a_valid);
    c_arb_read_only: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
        i_rd_valid && !i_wr_valid && o_rd_gnt && !o_wr_gnt);
    c_arb_write_only: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
        !i_rd_valid && i_wr_valid && !o_rd_gnt && o_wr_gnt);
    c_arb_first_tie: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
        !ref_granted && ref_tie && (o_rd_gnt != o_wr_gnt));
    c_arb_policy_boundary: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
        ref_tie &&
        ((PARA_ARB_MODE == 0 && ref_previous_tie_read && o_wr_gnt) ||
         (PARA_ARB_MODE == 1 && PARA_ARB_LIMIT == 0 && o_rd_gnt) ||
         (PARA_ARB_MODE == 2 && PARA_ARB_LIMIT == 0 && o_wr_gnt) ||
         (PARA_ARB_MODE == 1 && PARA_ARB_LIMIT > 0 && ref_preferred_ties == PARA_ARB_LIMIT && o_wr_gnt) ||
         (PARA_ARB_MODE == 2 && PARA_ARB_LIMIT > 0 && ref_preferred_ties == PARA_ARB_LIMIT && o_rd_gnt)));
endmodule
