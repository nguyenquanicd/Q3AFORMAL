// Verification-only wrapper for the Q3AFORMAL event-mask profile.
// It adds no functional logic and does not modify or preprocess the DUT RTL.
module axi2tlul_formal_top #(
  // Parameter Description: width of the data buses of the AXI and TL-UL sides (one value for both).
  // Parameter values: 32, 64, 128, 256, 512, or 1024; default is 32.
  // Parameter unit: bit
  parameter logic [31:0] PARA_DATA_W = 32,
  // Parameter Description: width of the addresses of the AXI and TL-UL sides.
  // Parameter values: 12 to 64; default is 32.
  // Parameter unit: bit
  parameter logic [31:0] PARA_ADDR_W = 32,
  // Parameter Description: width of the AXI IDs (AWID, ARID, BID, RID).
  // Parameter values: 1 to 32; default is 8.
  // Parameter unit: bit
  parameter logic [31:0] PARA_AXI_ID_W = 8,
  // Parameter Description: width of the TL-UL source field (tag): direction bit plus slot index.
  // Parameter values: at least LPARA_SLOT_W + 1, at most 32; default is 8.
  // Parameter unit: bit
  parameter logic [31:0] PARA_TL_SRC_W = 8,
  // Parameter Description: width of the TL-UL a_user field; bits above 17 are reserved (0).
  // Parameter values: 18 to 64; default is 18.
  // Parameter unit: bit
  parameter logic [31:0] PARA_TL_AUSER_W = 18,
  // Parameter Description: width of the TL-UL d_user input, which is ignored.
  // Parameter values: 1 to 64; default is 14.
  // Parameter unit: bit
  parameter logic [31:0] PARA_TL_DUSER_W = 14,
  // Parameter Description: width of the TL-UL d_sink input, which is ignored.
  // Parameter values: 1 to 8; default is 1.
  // Parameter unit: bit
  parameter logic [31:0] PARA_TL_SINK_W = 1,
  // Parameter Description: number of read slots, the maximum number of outstanding read beats.
  // Parameter values: power of two from 2 to 128; default is 16.
  // Parameter unit: count
  parameter logic [31:0] PARA_NUM_RD = 16,
  // Parameter Description: number of write slots, the maximum number of outstanding write beats.
  // Parameter values: power of two from 2 to 128; default is 16.
  // Parameter unit: count
  parameter logic [31:0] PARA_NUM_WR = 16,
  // Parameter Description: number of read ID contexts, the AXI IDs with read beats in flight.
  // Parameter values: 1 to PARA_NUM_RD; default is 4.
  // Parameter unit: count
  parameter logic [31:0] PARA_NUM_ID_RD = 4,
  // Parameter Description: number of write ID contexts, the AXI IDs with write beats in flight.
  // Parameter values: 1 to PARA_NUM_WR; default is 4.
  // Parameter unit: count
  parameter logic [31:0] PARA_NUM_ID_WR = 4,
  // Parameter Description: arbitration of read and write requests on TL-UL channel A.
  // Parameter values: 0 = round-robin, 1 = read priority, 2 = write priority; default is 0.
  // Parameter unit: none
  parameter logic [31:0] PARA_ARB_MODE = 0,
  parameter logic [31:0] PARA_ARB_LIMIT = 0,
  // Parameter Description: implementation of the read data storage, 0 = array, 1 = macro wrapper.
  // Parameter values: 0 or 1; default is 0.
  // Parameter unit: none
  parameter logic [31:0] PARA_STORE_MACRO = 0,
  localparam logic [31:0] LPARA_STRB_W = PARA_DATA_W / 8,
  localparam logic [31:0] LPARA_SIZE_W = $clog2($clog2(PARA_DATA_W / 8) + 1),
  localparam logic [31:0] LPARA_RD_IDX_W = $clog2(PARA_NUM_RD),
  localparam logic [31:0] LPARA_WR_IDX_W = $clog2(PARA_NUM_WR),
  localparam logic [31:0] LPARA_CNT_W = $clog2(PARA_NUM_RD) + 1,
  localparam logic [31:0] LPARA_AR_W = PARA_AXI_ID_W + PARA_ADDR_W + 14,
  localparam logic [31:0] LPARA_W_W = PARA_DATA_W + PARA_DATA_W / 8 + 1
) (
  // Clock and reset
  input  wire                        i_clk_main,
  input  wire                        i_rst_n_main,

  // AXI4 write address channel
  input  wire                        i_axi_awvalid,
  output logic                       o_axi_awready,
  input  wire  [PARA_AXI_ID_W-1:0]   i_axi_awid,
  input  wire  [PARA_ADDR_W-1:0]     i_axi_awaddr,
  input  wire  [7:0]                 i_axi_awlen,
  input  wire  [2:0]                 i_axi_awsize,
  input  wire  [1:0]                 i_axi_awburst,
  input  wire                        i_axi_awlock,
  input  wire  [3:0]                 i_axi_awcache,
  input  wire  [2:0]                 i_axi_awprot,
  input  wire  [3:0]                 i_axi_awqos,
  input  wire  [3:0]                 i_axi_awregion,

  // AXI4 write data channel
  input  wire                        i_axi_wvalid,
  output logic                       o_axi_wready,
  input  wire  [PARA_DATA_W-1:0]     i_axi_wdata,
  input  wire  [LPARA_STRB_W-1:0]    i_axi_wstrb,
  input  wire                        i_axi_wlast,

  // AXI4 write response channel
  output logic                       o_axi_bvalid,
  input  wire                        i_axi_bready,
  output logic [PARA_AXI_ID_W-1:0]   o_axi_bid,
  output logic [1:0]                 o_axi_bresp,

  // AXI4 read address channel
  input  wire                        i_axi_arvalid,
  output logic                       o_axi_arready,
  input  wire  [PARA_AXI_ID_W-1:0]   i_axi_arid,
  input  wire  [PARA_ADDR_W-1:0]     i_axi_araddr,
  input  wire  [7:0]                 i_axi_arlen,
  input  wire  [2:0]                 i_axi_arsize,
  input  wire  [1:0]                 i_axi_arburst,
  input  wire                        i_axi_arlock,
  input  wire  [3:0]                 i_axi_arcache,
  input  wire  [2:0]                 i_axi_arprot,
  input  wire  [3:0]                 i_axi_arqos,
  input  wire  [3:0]                 i_axi_arregion,

  // AXI4 read data channel
  output logic                       o_axi_rvalid,
  input  wire                        i_axi_rready,
  output logic [PARA_AXI_ID_W-1:0]   o_axi_rid,
  output logic [PARA_DATA_W-1:0]     o_axi_rdata,
  output logic [1:0]                 o_axi_rresp,
  output logic                       o_axi_rlast,

  // TL-UL request channel A
  output logic                       o_tl_a_valid,
  input  wire                        i_tl_a_ready,
  output logic [2:0]                 o_tl_a_opcode,
  output logic [2:0]                 o_tl_a_param,
  output logic [LPARA_SIZE_W-1:0]    o_tl_a_size,
  output logic [PARA_TL_SRC_W-1:0]   o_tl_a_src,
  output logic [PARA_ADDR_W-1:0]     o_tl_a_addr,
  output logic [LPARA_STRB_W-1:0]    o_tl_a_mask,
  output logic [PARA_DATA_W-1:0]     o_tl_a_data,
  output logic [PARA_TL_AUSER_W-1:0] o_tl_a_user,

  // TL-UL response channel D
  input  wire                        i_tl_d_valid,
  output logic                       o_tl_d_ready,
  input  wire  [2:0]                 i_tl_d_opcode,
  input  wire  [2:0]                 i_tl_d_param,
  input  wire  [LPARA_SIZE_W-1:0]    i_tl_d_size,
  input  wire  [PARA_TL_SRC_W-1:0]   i_tl_d_src,
  input  wire  [PARA_TL_SINK_W-1:0]  i_tl_d_sink,
  input  wire  [PARA_DATA_W-1:0]     i_tl_d_data,
  input  wire  [PARA_TL_DUSER_W-1:0] i_tl_d_user,
  input  wire                        i_tl_d_err,

  // Status pulses
  output logic                       o_evt_orphan_resp,
  output logic                       o_evt_bad_resp,
  output logic                       o_evt_axi_err_rd,
  output logic                       o_evt_axi_err_wr
);
  m_vlsit_axi2tlul_top #(
    .PARA_DATA_W(PARA_DATA_W),
    .PARA_ADDR_W(PARA_ADDR_W),
    .PARA_AXI_ID_W(PARA_AXI_ID_W),
    .PARA_TL_SRC_W(PARA_TL_SRC_W),
    .PARA_TL_AUSER_W(PARA_TL_AUSER_W),
    .PARA_TL_DUSER_W(PARA_TL_DUSER_W),
    .PARA_TL_SINK_W(PARA_TL_SINK_W),
    .PARA_NUM_RD(PARA_NUM_RD),
    .PARA_NUM_WR(PARA_NUM_WR),
    .PARA_NUM_ID_RD(PARA_NUM_ID_RD),
    .PARA_NUM_ID_WR(PARA_NUM_ID_WR),
    .PARA_ARB_MODE(PARA_ARB_MODE),
    .PARA_ARB_LIMIT(PARA_ARB_LIMIT),
    .PARA_STORE_MACRO(PARA_STORE_MACRO)
  ) dut (
    .i_clk_main(i_clk_main),
    .i_rst_n_main(i_rst_n_main),
    .i_axi_awvalid(i_axi_awvalid),
    .o_axi_awready(o_axi_awready),
    .i_axi_awid(i_axi_awid),
    .i_axi_awaddr(i_axi_awaddr),
    .i_axi_awlen(i_axi_awlen),
    .i_axi_awsize(i_axi_awsize),
    .i_axi_awburst(i_axi_awburst),
    .i_axi_awlock(i_axi_awlock),
    .i_axi_awcache(i_axi_awcache),
    .i_axi_awprot(i_axi_awprot),
    .i_axi_awqos(i_axi_awqos),
    .i_axi_awregion(i_axi_awregion),
    .i_axi_wvalid(i_axi_wvalid),
    .o_axi_wready(o_axi_wready),
    .i_axi_wdata(i_axi_wdata),
    .i_axi_wstrb(i_axi_wstrb),
    .i_axi_wlast(i_axi_wlast),
    .o_axi_bvalid(o_axi_bvalid),
    .i_axi_bready(i_axi_bready),
    .o_axi_bid(o_axi_bid),
    .o_axi_bresp(o_axi_bresp),
    .i_axi_arvalid(i_axi_arvalid),
    .o_axi_arready(o_axi_arready),
    .i_axi_arid(i_axi_arid),
    .i_axi_araddr(i_axi_araddr),
    .i_axi_arlen(i_axi_arlen),
    .i_axi_arsize(i_axi_arsize),
    .i_axi_arburst(i_axi_arburst),
    .i_axi_arlock(i_axi_arlock),
    .i_axi_arcache(i_axi_arcache),
    .i_axi_arprot(i_axi_arprot),
    .i_axi_arqos(i_axi_arqos),
    .i_axi_arregion(i_axi_arregion),
    .o_axi_rvalid(o_axi_rvalid),
    .i_axi_rready(i_axi_rready),
    .o_axi_rid(o_axi_rid),
    .o_axi_rdata(o_axi_rdata),
    .o_axi_rresp(o_axi_rresp),
    .o_axi_rlast(o_axi_rlast),
    .o_tl_a_valid(o_tl_a_valid),
    .i_tl_a_ready(i_tl_a_ready),
    .o_tl_a_opcode(o_tl_a_opcode),
    .o_tl_a_param(o_tl_a_param),
    .o_tl_a_size(o_tl_a_size),
    .o_tl_a_src(o_tl_a_src),
    .o_tl_a_addr(o_tl_a_addr),
    .o_tl_a_mask(o_tl_a_mask),
    .o_tl_a_data(o_tl_a_data),
    .o_tl_a_user(o_tl_a_user),
    .i_tl_d_valid(i_tl_d_valid),
    .o_tl_d_ready(o_tl_d_ready),
    .i_tl_d_opcode(i_tl_d_opcode),
    .i_tl_d_param(i_tl_d_param),
    .i_tl_d_size(i_tl_d_size),
    .i_tl_d_src(i_tl_d_src),
    .i_tl_d_sink(i_tl_d_sink),
    .i_tl_d_data(i_tl_d_data),
    .i_tl_d_user(i_tl_d_user),
    .i_tl_d_err(i_tl_d_err),
    .o_evt_orphan_resp(o_evt_orphan_resp),
    .o_evt_bad_resp(o_evt_bad_resp),
    .o_evt_axi_err_rd(o_evt_axi_err_rd),
    .o_evt_axi_err_wr(o_evt_axi_err_wr)
  );
  axi2tlul_sva_checker #(
    .PARA_DATA_W(PARA_DATA_W),
    .PARA_ADDR_W(PARA_ADDR_W),
    .PARA_AXI_ID_W(PARA_AXI_ID_W),
    .PARA_TL_SRC_W(PARA_TL_SRC_W),
    .PARA_TL_AUSER_W(PARA_TL_AUSER_W),
    .PARA_TL_DUSER_W(PARA_TL_DUSER_W),
    .PARA_TL_SINK_W(PARA_TL_SINK_W),
    .PARA_NUM_RD(PARA_NUM_RD),
    .PARA_NUM_WR(PARA_NUM_WR),
    .PARA_NUM_ID_RD(PARA_NUM_ID_RD),
    .PARA_NUM_ID_WR(PARA_NUM_ID_WR),
    .PARA_ARB_MODE(PARA_ARB_MODE),
    .PARA_ARB_LIMIT(PARA_ARB_LIMIT),
    .PARA_STORE_MACRO(PARA_STORE_MACRO)
  ) u_sva (
    .i_clk_main(i_clk_main),
    .i_rst_n_main(i_rst_n_main),
    .i_axi_awvalid(i_axi_awvalid),
    .o_axi_awready(o_axi_awready),
    .i_axi_awid(i_axi_awid),
    .i_axi_awaddr(i_axi_awaddr),
    .i_axi_awlen(i_axi_awlen),
    .i_axi_awsize(i_axi_awsize),
    .i_axi_awburst(i_axi_awburst),
    .i_axi_awlock(i_axi_awlock),
    .i_axi_awcache(i_axi_awcache),
    .i_axi_awprot(i_axi_awprot),
    .i_axi_awqos(i_axi_awqos),
    .i_axi_awregion(i_axi_awregion),
    .i_axi_wvalid(i_axi_wvalid),
    .o_axi_wready(o_axi_wready),
    .i_axi_wdata(i_axi_wdata),
    .i_axi_wstrb(i_axi_wstrb),
    .i_axi_wlast(i_axi_wlast),
    .o_axi_bvalid(o_axi_bvalid),
    .i_axi_bready(i_axi_bready),
    .o_axi_bid(o_axi_bid),
    .o_axi_bresp(o_axi_bresp),
    .i_axi_arvalid(i_axi_arvalid),
    .o_axi_arready(o_axi_arready),
    .i_axi_arid(i_axi_arid),
    .i_axi_araddr(i_axi_araddr),
    .i_axi_arlen(i_axi_arlen),
    .i_axi_arsize(i_axi_arsize),
    .i_axi_arburst(i_axi_arburst),
    .i_axi_arlock(i_axi_arlock),
    .i_axi_arcache(i_axi_arcache),
    .i_axi_arprot(i_axi_arprot),
    .i_axi_arqos(i_axi_arqos),
    .i_axi_arregion(i_axi_arregion),
    .o_axi_rvalid(o_axi_rvalid),
    .i_axi_rready(i_axi_rready),
    .o_axi_rid(o_axi_rid),
    .o_axi_rdata(o_axi_rdata),
    .o_axi_rresp(o_axi_rresp),
    .o_axi_rlast(o_axi_rlast),
    .o_tl_a_valid(o_tl_a_valid),
    .i_tl_a_ready(i_tl_a_ready),
    .o_tl_a_opcode(o_tl_a_opcode),
    .o_tl_a_param(o_tl_a_param),
    .o_tl_a_size(o_tl_a_size),
    .o_tl_a_src(o_tl_a_src),
    .o_tl_a_addr(o_tl_a_addr),
    .o_tl_a_mask(o_tl_a_mask),
    .o_tl_a_data(o_tl_a_data),
    .o_tl_a_user(o_tl_a_user),
    .i_tl_d_valid(i_tl_d_valid),
    .o_tl_d_ready(o_tl_d_ready),
    .i_tl_d_opcode(i_tl_d_opcode),
    .i_tl_d_param(i_tl_d_param),
    .i_tl_d_size(i_tl_d_size),
    .i_tl_d_src(i_tl_d_src),
    .i_tl_d_sink(i_tl_d_sink),
    .i_tl_d_data(i_tl_d_data),
    .i_tl_d_user(i_tl_d_user),
    .i_tl_d_err(i_tl_d_err),
    .o_evt_orphan_resp(o_evt_orphan_resp),
    .o_evt_bad_resp(o_evt_bad_resp),
    .o_evt_axi_err_rd(o_evt_axi_err_rd),
    .o_evt_axi_err_wr(o_evt_axi_err_wr)
  );
`ifdef Q3A_RESET_AND_D_RESPONSE
  // Sample the state after any asynchronous reset, including one between
  // functional clock edges. Reset takes effect on the modeled transition.
  logic first_cycle_since_reset;
  logic post_reset_ports_zero, post_reset_queues_empty, reset_flush_invariant;
  always_ff @(posedge i_clk_main or negedge i_rst_n_main) begin
    if (!i_rst_n_main) first_cycle_since_reset <= 1'b1;
    else first_cycle_since_reset <= 1'b0;
  end
  assign post_reset_ports_zero =
      {o_axi_awready, o_axi_wready, o_axi_bvalid, o_axi_bid, o_axi_bresp,
       o_axi_arready, o_axi_rvalid, o_axi_rid, o_axi_rdata, o_axi_rresp, o_axi_rlast,
       o_tl_a_valid, o_tl_a_opcode, o_tl_a_param, o_tl_a_size, o_tl_a_src, o_tl_a_addr,
       o_tl_a_mask, o_tl_a_data, o_tl_a_user, o_tl_d_ready,
       o_evt_orphan_resp, o_evt_bad_resp, o_evt_axi_err_rd, o_evt_axi_err_wr} == '0;
  assign post_reset_queues_empty = !dut.w_rd_pin_valid && !dut.w_wr_pin_valid &&
      (dut.u_rd_req.reg_fsm_rd_current_state == 0) &&
      (dut.u_wr_req.reg_fsm_wr_current_state == 0) &&
      {dut.u_ar_skid.reg_cnt, dut.u_aw_skid.reg_cnt, dut.u_w_skid.reg_cnt} == '0 &&
      {dut.u_rd_rob.reg_busy, dut.u_rd_rob.reg_pend, dut.u_rd_rob.reg_done,
       dut.u_rd_rob.reg_ctx_valid, dut.u_rd_rob.reg_r_active, dut.u_rd_rob.reg_pf_valid,
       dut.u_wr_rob.reg_busy, dut.u_wr_rob.reg_pend, dut.u_wr_rob.reg_done,
       dut.u_wr_rob.reg_ctx_valid, dut.u_wr_rob.reg_ctx_err} == '0 &&
      dut.u_rd_rob.reg_free_cnt == PARA_NUM_RD && dut.u_wr_rob.reg_free_cnt == PARA_NUM_WR;
  assign reset_flush_invariant = !first_cycle_since_reset ||
      (post_reset_ports_zero && post_reset_queues_empty);
  as_reset_output_and_queue_flush: assert property (@(posedge i_clk_main)
    disable iff (!i_rst_n_main) reset_flush_invariant);

  // Check safety from reset through the entire epoch before new AXI
  // traffic. Arbitrary D traffic may raise only the orphan status.
  logic reset_epoch_no_ingress, reset_epoch_idle_invariant;
  wire reset_epoch_ax_handshake;
  assign reset_epoch_ax_handshake = (i_axi_arvalid && o_axi_arready) ||
      (i_axi_awvalid && o_axi_awready) || (i_axi_wvalid && o_axi_wready);
  always_ff @(posedge i_clk_main or negedge i_rst_n_main) begin
    if (!i_rst_n_main) reset_epoch_no_ingress <= 1'b1;
    else if (reset_epoch_ax_handshake) reset_epoch_no_ingress <= 1'b0;
  end
  assign reset_epoch_idle_invariant = !reset_epoch_no_ingress ||
      (post_reset_queues_empty && !o_tl_a_valid && !o_axi_rvalid && !o_axi_bvalid &&
       !o_evt_bad_resp && !o_evt_axi_err_rd && !o_evt_axi_err_wr);
  as_reset_no_old_epoch_completion: assert property (@(posedge i_clk_main)
    disable iff (!i_rst_n_main) reset_epoch_idle_invariant);

  // The specification identifies the full source tag by direction and
  // slot. An exact match against a pending entry excludes upper-bit aliases.
  localparam int D_DIRECTION = $clog2(PARA_NUM_RD > PARA_NUM_WR ? PARA_NUM_RD : PARA_NUM_WR);
  logic [PARA_NUM_RD-1:0] d_pending_read_match, d_pending_read_low_match;
  logic [PARA_NUM_WR-1:0] d_pending_write_match;
  for (genvar slot = 0; slot < PARA_NUM_RD; slot = slot + 1) begin : g_d_pending_read
    assign d_pending_read_match[slot] = dut.u_rd_rob.reg_pend[slot] &&
        i_tl_d_src == PARA_TL_SRC_W'(slot);
    assign d_pending_read_low_match[slot] = dut.u_rd_rob.reg_pend[slot] &&
        i_tl_d_src[D_DIRECTION:0] == (D_DIRECTION + 1)'(slot);
  end
  for (genvar slot = 0; slot < PARA_NUM_WR; slot = slot + 1) begin : g_d_pending_write
    localparam int WRITE_TAG = (1 << D_DIRECTION) + slot;
    assign d_pending_write_match[slot] = dut.u_wr_rob.reg_pend[slot] &&
        i_tl_d_src == PARA_TL_SRC_W'(WRITE_TAG);
  end
  wire d_accept, d_matches_read, d_matches_write, d_orphan_now, d_bad_now;
  logic expected_orphan_event, expected_bad_event, d_event_invariant;
  assign d_accept = i_tl_d_valid && o_tl_d_ready;
  assign d_matches_read = |d_pending_read_match;
  assign d_matches_write = |d_pending_write_match;
  assign d_orphan_now = d_accept && !d_matches_read && !d_matches_write;
  assign d_bad_now = d_accept && ((d_matches_read && i_tl_d_opcode != 3'h1) ||
                                   (d_matches_write && i_tl_d_opcode != 3'h0));
  always_ff @(posedge i_clk_main or negedge i_rst_n_main) begin
    if (!i_rst_n_main) begin
      expected_orphan_event <= 1'b0;
      expected_bad_event <= 1'b0;
    end else begin
      expected_orphan_event <= d_orphan_now;
      expected_bad_event <= d_bad_now;
    end
  end
  assign d_event_invariant = o_evt_orphan_resp == expected_orphan_event &&
                             o_evt_bad_resp == expected_bad_event;
  as_d_status_matches_pending_tag: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    d_event_invariant);
  as_orphan_d_cannot_complete_slot: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    d_orphan_now |-> !dut.w_store_wr_en &&
       !(dut.w_rd_cmp_valid && dut.u_rd_rob.w_cmp_pend) &&
       !(dut.w_wr_cmp_valid && dut.u_wr_rob.w_cmp_pend));

  wire reset_cover_ingress_closed;
  assign reset_cover_ingress_closed = (!i_axi_awvalid || o_axi_awready) &&
      (!i_axi_wvalid || o_axi_wready) && (!i_axi_arvalid || o_axi_arready);
  c_reset_between_edges_flushes_both: cover property (@(posedge i_clk_main)
    (i_rst_n_main && !first_cycle_since_reset &&
     (|dut.u_rd_rob.reg_pend) && (|dut.u_wr_rob.reg_pend) &&
     reset_cover_ingress_closed && !d_accept)
    ##1 (i_rst_n_main && first_cycle_since_reset &&
         post_reset_ports_zero && post_reset_queues_empty && reset_cover_ingress_closed));
  // REQ-RESET-001, literal storage interpretation for the array configuration.
  // The preceding write seeds the data concretely before reset.
  wire [PARA_DATA_W-1:0] reset_observed_storage_word;
  assign reset_observed_storage_word = dut.u_rd_store.gen_array.reg_mem[0];
  as_literal_reset_clears_written_storage: assert property (@(posedge i_clk_main)
    (i_rst_n_main && dut.w_store_wr_en && dut.w_store_wr_addr == 0 &&
     dut.w_store_wr_data != '0)
    |=> (!i_rst_n_main || !first_cycle_since_reset || !reset_cover_ingress_closed ||
         reset_observed_storage_word == '0));

  c_high_source_tag_orphan: cover property (@(posedge i_clk_main)
    (i_rst_n_main && d_accept && ((i_tl_d_src >> (D_DIRECTION + 1)) != '0) &&
     (|d_pending_read_low_match) && reset_cover_ingress_closed)
    ##1 (i_rst_n_main && o_evt_orphan_resp && !o_evt_bad_resp && reset_cover_ingress_closed));
`endif
`ifdef Q3A_ATTRIBUTES
  logic normal_axi_response_codes;
  assign normal_axi_response_codes = (!o_axi_rvalid || !o_axi_rresp[0]) &&
                                     (!o_axi_bvalid || !o_axi_bresp[0]);

  // Independent instruction-bit queue for each accepted AXI address stream.
  // Direction 0 is read. Direction 1 is write.
  logic [1:0] attr_push, attr_pop, attr_in, attr_front, attr_active_instr;
  logic [1:0] attr_queue_ok, attr_burst_ok, attr_skid_offer_ok;
  assign attr_push = {i_axi_awvalid && o_axi_awready, i_axi_arvalid && o_axi_arready};
  assign attr_pop = {dut.w_aw_sk_valid && dut.w_aw_sk_ready, dut.w_ar_sk_valid && dut.w_ar_sk_ready};
  assign attr_in = {i_axi_awprot[2], i_axi_arprot[2]};
  for (genvar dir = 0; dir < 2; dir = dir + 1) begin : g_attributes
    logic [1:0] count, stored;
    logic [1:0] impl_count;
    logic impl_head, impl_tail, impl_ready, impl_valid, impl_offer;
    assign impl_count = dir == 0 ? dut.u_ar_skid.reg_cnt : dut.u_aw_skid.reg_cnt;
    assign impl_head = dir == 0 ? dut.u_ar_skid.reg_data_0[LPARA_AR_W-1] :
                                 dut.u_aw_skid.reg_data_0[LPARA_AR_W-1];
    assign impl_tail = dir == 0 ? dut.u_ar_skid.reg_data_1[LPARA_AR_W-1] :
                                 dut.u_aw_skid.reg_data_1[LPARA_AR_W-1];
    assign impl_ready = dir == 0 ? o_axi_arready : o_axi_awready;
    assign impl_valid = dir == 0 ? dut.w_ar_sk_valid : dut.w_aw_sk_valid;
    assign impl_offer = dir == 0 ? dut.w_ar_sk_data[LPARA_AR_W-1] : dut.w_aw_sk_data[LPARA_AR_W-1];
    assign attr_front[dir] = count == 0 ? attr_in[dir] : stored[0];
    assign attr_queue_ok[dir] = count == impl_count && count <= 2 &&
        (count != 2 || !impl_ready) && (count == 0 || stored[0] == impl_head) &&
        (count != 2 || stored[1] == impl_tail);
    assign attr_skid_offer_ok[dir] = impl_valid == (count != 0 || attr_push[dir]) &&
        (!impl_valid || impl_offer == attr_front[dir]);
    always_ff @(posedge i_clk_main or negedge i_rst_n_main) begin
      if (!i_rst_n_main) begin
        count <= 0;
        stored <= '0;
        attr_active_instr[dir] <= 1'b0;
      end else begin
        count <= count + 2'(attr_push[dir]) - 2'(attr_pop[dir]);
        if (attr_pop[dir]) begin
          attr_active_instr[dir] <= attr_front[dir];
          if (count == 2) stored[0] <= stored[1];
          else if (count == 1 && attr_push[dir]) stored[0] <= attr_in[dir];
        end else if (attr_push[dir]) begin
          if (count == 0) stored[0] <= attr_in[dir];
          else if (count == 1) stored[1] <= attr_in[dir];
        end
      end
    end
  end
  assign attr_burst_ok[0] = !dut.w_rd_pin_valid || dut.w_rd_alloc_gen ||
      dut.u_rd_req.reg_instr == attr_active_instr[0];
  assign attr_burst_ok[1] = !dut.w_wr_pin_valid ||
      dut.u_wr_req.reg_instr == attr_active_instr[1];
  wire attr_instr_at_grant;
  logic [PARA_TL_AUSER_W-1:0] expected_a_user;
  logic attribute_mapping_ok, attribute_invariant;
  assign attr_instr_at_grant = dut.w_rd_req_gnt ?
      (dut.w_rd_pin_valid ? attr_active_instr[0] : attr_front[0]) :
      (dut.w_wr_pin_valid ? attr_active_instr[1] : attr_front[1]);
  always_ff @(posedge i_clk_main or negedge i_rst_n_main) begin
    if (!i_rst_n_main) expected_a_user <= '0;
    else if (dut.w_rd_req_gnt || dut.w_wr_req_gnt)
      expected_a_user <= PARA_TL_AUSER_W'({attr_instr_at_grant ? 4'h6 : 4'h9, 14'h3fff});
  end
  assign attribute_mapping_ok = !o_tl_a_valid || o_tl_a_user == expected_a_user;
  assign attribute_invariant = (&attr_queue_ok) && (&attr_burst_ok) &&
      (&attr_skid_offer_ok) && attribute_mapping_ok;
  as_a_user_from_accepted_axprot: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    attribute_mapping_ok);

  // Reference FIFO for the accepted W words. The expected mask and data
  // come from the FIFO head, including a transfer that bypasses an empty FIFO.
  logic [1:0] w_ref_count;
  logic [LPARA_W_W-1:0] w_ref_head, w_ref_tail;
  wire w_ref_push, w_ref_pop;
  wire [LPARA_W_W-1:0] w_ref_input, w_ref_word;
  wire w_ref_queue_ok, w_ref_offer_ok;
  assign w_ref_push = i_axi_wvalid && o_axi_wready;
  assign w_ref_pop = dut.w_w_sk_valid && dut.w_w_sk_ready;
  assign w_ref_input = {i_axi_wlast, i_axi_wstrb, i_axi_wdata};
  assign w_ref_word = w_ref_count == 0 ? w_ref_input : w_ref_head;
  assign w_ref_queue_ok = w_ref_count == dut.u_w_skid.reg_cnt && w_ref_count <= 2 &&
      (w_ref_count != 2 || !o_axi_wready) &&
      (w_ref_count == 0 || w_ref_head == dut.u_w_skid.reg_data_0) &&
      (w_ref_count != 2 || w_ref_tail == dut.u_w_skid.reg_data_1);
  assign w_ref_offer_ok = dut.w_w_sk_valid == (w_ref_count != 0 || w_ref_push) &&
      (!dut.w_w_sk_valid || dut.w_w_sk_data == w_ref_word);
  always_ff @(posedge i_clk_main or negedge i_rst_n_main) begin
    if (!i_rst_n_main) begin
      w_ref_count <= 0;
      w_ref_head <= '0;
      w_ref_tail <= '0;
    end else begin
      w_ref_count <= w_ref_count + 2'(w_ref_push) - 2'(w_ref_pop);
      if (w_ref_pop) begin
        if (w_ref_count == 2) w_ref_head <= w_ref_tail;
        else if (w_ref_count == 1 && w_ref_push) w_ref_head <= w_ref_input;
      end else if (w_ref_push) begin
        if (w_ref_count == 0) w_ref_head <= w_ref_input;
        else if (w_ref_count == 1) w_ref_tail <= w_ref_input;
      end
    end
  end

  // Construct the expected mask byte by byte from the W word and the
  // write beat geometry. Save the result when the arbiter grants.
  localparam int MASK_BYTE_BITS = $clog2(LPARA_STRB_W);
  wire [31:0] mask_offset, mask_bytes, mask_base, mask_start, mask_limit;
  wire [LPARA_STRB_W-1:0] mask_in, mask_region, mask_expected;
  assign mask_offset = 32'(dut.u_wr_req.w_cur_addr[MASK_BYTE_BITS-1:0]);
  assign mask_bytes = 32'd1 << dut.u_wr_req.w_cur_size;
  assign mask_base = mask_offset & ~(mask_bytes - 32'd1);
  assign mask_start = dut.u_wr_req.w_cur_first ? mask_offset : mask_base;
  assign mask_limit = mask_base + mask_bytes;
  assign mask_in = w_ref_word[PARA_DATA_W +: LPARA_STRB_W];
  for (genvar lane = 0; lane < LPARA_STRB_W; lane = lane + 1) begin : g_expected_mask
    assign mask_region[lane] = lane >= mask_base && lane < mask_limit;
    assign mask_expected[lane] = mask_in[lane] && lane >= mask_start && lane < mask_limit;
  end
  logic expected_a_write, expected_mask_full, expected_narrow;
  logic [LPARA_STRB_W-1:0] expected_a_mask, saved_wstrb;
  logic [PARA_DATA_W-1:0] expected_a_wdata;
  logic write_mask_invariant, write_path_invariant;
  always_ff @(posedge i_clk_main or negedge i_rst_n_main) begin
    if (!i_rst_n_main) begin
      expected_a_write <= 1'b0;
      expected_mask_full <= 1'b0;
      expected_narrow <= 1'b0;
      expected_a_mask <= '0;
      saved_wstrb <= '0;
      expected_a_wdata <= '0;
    end else begin
      if (dut.w_rd_req_gnt || dut.w_wr_req_gnt) expected_a_write <= dut.w_wr_req_gnt;
      if (dut.w_wr_req_gnt) begin
        expected_mask_full <= mask_expected == mask_region;
        expected_narrow <= mask_bytes < LPARA_STRB_W;
        expected_a_mask <= mask_expected;
        saved_wstrb <= mask_in;
        expected_a_wdata <= w_ref_word[PARA_DATA_W-1:0];
      end
    end
  end
  assign write_mask_invariant = !o_tl_a_valid ||
      (expected_a_write ? (o_tl_a_mask == expected_a_mask && o_tl_a_data == expected_a_wdata &&
          o_tl_a_opcode == (expected_mask_full ? 3'h0 : 3'h1)) : o_tl_a_opcode == 3'h4);
  assign write_path_invariant = w_ref_queue_ok && w_ref_offer_ok && write_mask_invariant;
  as_a_write_mask_and_opcode: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    write_mask_invariant);

  wire attribute_cover_sample, write_mask_cover_sample;
  assign attribute_cover_sample = o_tl_a_valid && i_tl_a_ready &&
      (!i_axi_arvalid || o_axi_arready) && (!i_axi_awvalid || o_axi_awready) &&
      (!i_axi_wvalid || o_axi_wready);
  assign write_mask_cover_sample = attribute_cover_sample && expected_a_write && write_mask_invariant;
  c_arprot_instruction: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    attribute_cover_sample && o_tl_a_opcode == 3'h4 && o_tl_a_user[17:14] == 4'h6);
  c_arprot_data: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    attribute_cover_sample && o_tl_a_opcode == 3'h4 && o_tl_a_user[17:14] == 4'h9);
  c_awprot_instruction: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    attribute_cover_sample && expected_a_write && o_tl_a_user[17:14] == 4'h6);
  c_awprot_data: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    attribute_cover_sample && expected_a_write && o_tl_a_user[17:14] == 4'h9);
  // Observe variation in ignored attributes on distinct accepted addresses.
  logic ar_attributes_seen, aw_attributes_seen, ar_attributes_varied, aw_attributes_varied;
  logic [11:0] prev_ar_attributes, prev_aw_attributes;
  always_ff @(posedge i_clk_main or negedge i_rst_n_main) begin
    if (!i_rst_n_main) begin
      ar_attributes_seen <= 1'b0;
      aw_attributes_seen <= 1'b0;
      ar_attributes_varied <= 1'b0;
      aw_attributes_varied <= 1'b0;
      prev_ar_attributes <= '0;
      prev_aw_attributes <= '0;
    end else begin
      if (attr_push[0]) begin
        ar_attributes_seen <= 1'b1;
        if (ar_attributes_seen && i_axi_arcache != prev_ar_attributes[11:8] &&
            i_axi_arqos != prev_ar_attributes[7:4] && i_axi_arregion != prev_ar_attributes[3:0])
          ar_attributes_varied <= 1'b1;
        prev_ar_attributes <= {i_axi_arcache, i_axi_arqos, i_axi_arregion};
      end
      if (attr_push[1]) begin
        aw_attributes_seen <= 1'b1;
        if (aw_attributes_seen && i_axi_awcache != prev_aw_attributes[11:8] &&
            i_axi_awqos != prev_aw_attributes[7:4] && i_axi_awregion != prev_aw_attributes[3:0])
          aw_attributes_varied <= 1'b1;
        prev_aw_attributes <= {i_axi_awcache, i_axi_awqos, i_axi_awregion};
      end
    end
  end
  c_ar_ignored_attributes_varied: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    attribute_cover_sample && ar_attributes_varied && o_tl_a_opcode == 3'h4 && attribute_mapping_ok);
  c_aw_ignored_attributes_varied: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    attribute_cover_sample && aw_attributes_varied && expected_a_write && attribute_mapping_ok);

  // Strobe patterns below exercise the four-lane CFG-FORMAL configuration.
  c_wstrb_full: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    write_mask_cover_sample && (&saved_wstrb) && !expected_narrow && o_tl_a_opcode == 3'h0);
  c_wstrb_partial_contiguous: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    write_mask_cover_sample && saved_wstrb == LPARA_STRB_W'(3) && !expected_narrow &&
    o_tl_a_mask == LPARA_STRB_W'(3) && o_tl_a_opcode == 3'h1);
  c_wstrb_single_lane: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    write_mask_cover_sample && saved_wstrb == LPARA_STRB_W'(4) && !expected_narrow &&
    o_tl_a_mask == LPARA_STRB_W'(4) && o_tl_a_opcode == 3'h1);
  c_wstrb_sparse: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    write_mask_cover_sample && saved_wstrb == LPARA_STRB_W'(5) && !expected_narrow &&
    o_tl_a_mask == LPARA_STRB_W'(5) && o_tl_a_opcode == 3'h1);
  c_wstrb_zero: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    write_mask_cover_sample && saved_wstrb == '0 && !expected_narrow &&
    o_tl_a_mask == '0 && o_tl_a_opcode == 3'h1);
  c_wstrb_narrow_sparse: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    write_mask_cover_sample && saved_wstrb == LPARA_STRB_W'(5) && expected_narrow &&
    o_tl_a_mask != '0 && o_tl_a_mask != saved_wstrb && o_tl_a_opcode == 3'h1);
  c_wstrb_narrow_full: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    write_mask_cover_sample && (&saved_wstrb) && expected_narrow && o_tl_a_opcode == 3'h0);
  c_wstrb_narrow_zero: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    write_mask_cover_sample && saved_wstrb == '0 && expected_narrow &&
    o_tl_a_mask == '0 && o_tl_a_opcode == 3'h1);
`endif
`ifdef Q3A_INTEGRATED_ELIGIBILITY
  // This run uses two ID contexts per direction. The 2-bit ID variant
  // permits a third ID to exercise exhaustion of both existing contexts.
  logic [1:0] rd_ctx_live, wr_ctx_live;
  logic [PARA_AXI_ID_W-1:0] rd_id0, rd_id1, wr_id0, wr_id1, rd_request_id, wr_request_id;
  logic [PARA_NUM_RD-1:0] rd_slots_busy;
  logic [PARA_NUM_WR-1:0] wr_slots_busy;
  logic rd_ctx_available, wr_ctx_available, rd_eligible, wr_eligible;
  logic [$clog2(PARA_NUM_RD):0] rd_free;
  logic [$clog2(PARA_NUM_WR):0] wr_free;
  assign rd_ctx_live = dut.u_rd_rob.reg_ctx_valid;
  assign wr_ctx_live = dut.u_wr_rob.reg_ctx_valid;
  assign rd_id0 = dut.u_rd_rob.reg_ctx_id[0];
  assign rd_id1 = dut.u_rd_rob.reg_ctx_id[1];
  assign wr_id0 = dut.u_wr_rob.reg_ctx_id[0];
  assign wr_id1 = dut.u_wr_rob.reg_ctx_id[1];
  assign rd_request_id = dut.w_rd_alloc_id;
  assign wr_request_id = dut.w_wr_alloc_id;
  assign rd_slots_busy = dut.u_rd_rob.reg_busy;
  assign wr_slots_busy = dut.u_wr_rob.reg_busy;
  assign rd_ctx_available = !(&rd_ctx_live) || rd_request_id == rd_id0 || rd_request_id == rd_id1;
  assign wr_ctx_available = !(&wr_ctx_live) || wr_request_id == wr_id0 || wr_request_id == wr_id1;

  always_comb begin
    rd_free = 0;
    for (int i = 0; i < PARA_NUM_RD; i = i + 1)
      if (!rd_slots_busy[i]) rd_free = rd_free + 1'b1;
    wr_free = 0;
    for (int i = 0; i < PARA_NUM_WR; i = i + 1)
      if (!wr_slots_busy[i]) wr_free = wr_free + 1'b1;
  end
  assign rd_eligible = rd_ctx_available && rd_free >= dut.w_rd_alloc_need;
  assign wr_eligible = wr_ctx_available && wr_free > 0;

  // The first legal request is presented only after the allocator
  // accepts the independently calculated burst reservation.
  logic [8:0] read_first_beat_count;
  logic [$clog2(PARA_NUM_RD):0] read_first_need;
  logic read_first_reservation_ok;
  assign read_first_beat_count = {1'b0, dut.u_rd_req.w_ar_len} + 9'd1;
  assign read_first_need = read_first_beat_count > 9'(PARA_NUM_RD) ?
                           ($clog2(PARA_NUM_RD) + 1)'(PARA_NUM_RD) :
                           ($clog2(PARA_NUM_RD) + 1)'(read_first_beat_count);
  assign read_first_reservation_ok = dut.w_rd_pin_valid || !dut.w_rd_req_valid ||
      (dut.w_rd_alloc_ok && dut.w_rd_alloc_need == read_first_need);
  as_integrated_rd_first_reservation: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    read_first_reservation_ok);

  // Once a legal burst has issued its first beat, the request engine
  // must keep a context for the pinned ID until it issues the tail.
  logic read_pin_has_context;
  assign read_pin_has_context = !dut.w_rd_pin_valid || dut.w_rd_alloc_gen ||
      (rd_ctx_live[0] && rd_id0 == dut.w_rd_pin_id) ||
      (rd_ctx_live[1] && rd_id1 == dut.w_rd_pin_id);
  as_integrated_rd_pin_has_context: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    read_pin_has_context);

  // Producer obligation for the read ROB's nonzero slot demand.
  as_integrated_rd_need_range: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    dut.w_rd_alloc_need >= 1 && dut.w_rd_alloc_need <= PARA_NUM_RD);
  as_integrated_rd_allocation_gate: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    dut.w_rd_alloc_ok == rd_eligible);
  as_integrated_wr_allocation_gate: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    dut.w_wr_alloc_ok == wr_eligible);
  // Check the composition boundary separately from the slot-table invariants.
  as_integrated_grants_join_allocation: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    (!dut.w_rd_req_gnt || (dut.w_rd_req_valid && dut.w_rd_alloc_ok && dut.w_rd_alloc_en)) &&
    (!dut.w_wr_req_gnt || (dut.w_wr_req_valid && dut.w_wr_alloc_ok && dut.w_wr_alloc_en)) &&
    !(dut.w_rd_req_gnt && dut.w_wr_req_gnt));
  as_integrated_grants_use_eligible_requests: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    (!dut.w_rd_req_gnt || (rd_eligible && dut.w_rd_req_valid && dut.w_rd_alloc_en)) &&
    (!dut.w_wr_req_gnt || (wr_eligible && dut.w_wr_req_valid && dut.w_wr_alloc_en)) &&
    !(dut.w_rd_req_gnt && dut.w_wr_req_gnt));
  as_integrated_rd_context_ids_unique: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    !(&rd_ctx_live) || rd_id0 != rd_id1);
  as_integrated_wr_context_ids_unique: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    !(&wr_ctx_live) || wr_id0 != wr_id1);

  logic rd_ctx_wait, wr_ctx_wait, input_tail_closed;
  assign rd_ctx_wait = dut.w_ar_sk_valid && !dut.w_rd_pin_valid && !dut.w_rd_alloc_gen &&
                       !dut.u_rd_req.w_illegal && !rd_ctx_available &&
                       rd_free >= dut.w_rd_alloc_need && !dut.w_rd_req_valid && !dut.w_rd_req_gnt;
  assign wr_ctx_wait = dut.w_aw_sk_valid && dut.w_w_sk_valid && !dut.w_wr_pin_valid &&
                       !dut.w_wr_alloc_gen && !dut.u_wr_req.w_illegal &&
                       !wr_ctx_available && wr_free > 0 && !dut.w_wr_req_valid && !dut.w_wr_req_gnt;
  assign input_tail_closed = (!i_axi_arvalid || o_axi_arready) &&
                             (!i_axi_awvalid || o_axi_awready) &&
                             (!i_axi_wvalid || o_axi_wready);
  logic rd_wait_seen, wr_wait_seen;
  logic [PARA_AXI_ID_W-1:0] rd_wait_id, wr_wait_id;
  always_ff @(posedge i_clk_main, negedge i_rst_n_main) begin
    if (!i_rst_n_main) begin
      rd_wait_seen <= 1'b0;
      wr_wait_seen <= 1'b0;
      rd_wait_id <= '0;
      wr_wait_id <= '0;
    end else begin
      if (rd_ctx_wait) begin
        rd_wait_seen <= 1'b1;
        rd_wait_id <= rd_request_id;
      end else if (dut.w_ar_sk_valid && dut.w_ar_sk_ready) rd_wait_seen <= 1'b0;
      if (wr_ctx_wait) begin
        wr_wait_seen <= 1'b1;
        wr_wait_id <= wr_request_id;
      end else if (dut.w_aw_sk_valid && dut.w_aw_sk_ready) wr_wait_seen <= 1'b0;
    end
  end
  c_integrated_rd_context_wait_resume: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    input_tail_closed && rd_wait_seen && rd_wait_id == rd_request_id && !(&rd_ctx_live) && rd_eligible && dut.w_rd_req_gnt);
  c_integrated_wr_context_wait_resume: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    input_tail_closed && wr_wait_seen && wr_wait_id == wr_request_id && !(&wr_ctx_live) && wr_eligible && dut.w_wr_req_gnt);
  c_integrated_eligible_tie: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    input_tail_closed && rd_eligible && wr_eligible && dut.w_rd_req_valid && dut.w_wr_req_valid &&
    (dut.w_rd_req_gnt != dut.w_wr_req_gnt));
`endif

endmodule
