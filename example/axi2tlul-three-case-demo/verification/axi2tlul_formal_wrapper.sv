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
`ifdef Q3A_RESET_FOUR_STATE
  logic reset_has_run;
  always_ff @(posedge i_clk_main or negedge i_rst_n_main) begin
    if (!i_rst_n_main) reset_has_run <= 1'b1;
    else reset_has_run <= reset_has_run;
  end
  // The bridge assumes binary functional input signals. State retains its
  // four-state initialization, and payload checks begin after reset.
  as_four_state_inputs_known: assume property (@(posedge i_clk_main)
    !$isunknown({i_axi_awvalid, i_axi_awid, i_axi_awaddr, i_axi_awlen, i_axi_awsize, i_axi_awburst, i_axi_awprot,
                 i_axi_wvalid, i_axi_wdata, i_axi_wstrb, i_axi_wlast, i_axi_bready,
                 i_axi_arvalid, i_axi_arid, i_axi_araddr, i_axi_arlen, i_axi_arsize, i_axi_arburst, i_axi_arprot,
                 i_axi_rready, i_tl_a_ready, i_tl_d_valid, i_tl_d_opcode, i_tl_d_src, i_tl_d_data, i_tl_d_err}));
  as_four_state_valid_payload_known: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    (reset_has_run === 1'b1) |->
      (!$isunknown({o_axi_rvalid, o_axi_bvalid, o_tl_a_valid}) &&
       (o_axi_rvalid !== 1'b1 || !$isunknown({o_axi_rid, o_axi_rdata, o_axi_rresp, o_axi_rlast})) &&
       (o_axi_bvalid !== 1'b1 || !$isunknown({o_axi_bid, o_axi_bresp})) &&
       (o_tl_a_valid !== 1'b1 || !$isunknown({o_tl_a_opcode, o_tl_a_param, o_tl_a_size, o_tl_a_src,
                                           o_tl_a_addr, o_tl_a_mask, o_tl_a_data, o_tl_a_user}))));
  as_four_state_a_payload_known: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    (reset_has_run === 1'b1) |-> !$isunknown(o_tl_a_valid) &&
      (o_tl_a_valid !== 1'b1 || !$isunknown({o_tl_a_opcode, o_tl_a_param, o_tl_a_size, o_tl_a_src,
                                           o_tl_a_addr, o_tl_a_mask, o_tl_a_data, o_tl_a_user})));
  as_four_state_r_payload_known: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    (reset_has_run === 1'b1) |-> !$isunknown(o_axi_rvalid) &&
      (o_axi_rvalid !== 1'b1 || !$isunknown({o_axi_rid, o_axi_rdata, o_axi_rresp, o_axi_rlast})));
  as_four_state_b_payload_known: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    (reset_has_run === 1'b1) |-> !$isunknown(o_axi_bvalid) &&
      (o_axi_bvalid !== 1'b1 || !$isunknown({o_axi_bid, o_axi_bresp})));
  c_four_state_after_reset_read: cover property (@(posedge i_clk_main)
    i_rst_n_main && (reset_has_run === 1'b1) && (o_axi_rvalid === 1'b1) && i_axi_rready);
  c_four_state_after_reset_write: cover property (@(posedge i_clk_main)
    i_rst_n_main && (reset_has_run === 1'b1) && (o_axi_bvalid === 1'b1) && i_axi_bready);
`else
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
`endif
`ifdef Q3A_PERF_STREAM_ENV
  // Two consecutive two-beat bursts in one direction, with no competing
  // source. The manager holds each item until accepted. The ideal device
  // returns each accepted A beat's exact tag one clock later.
`ifdef Q3A_PERF_STREAM_WRITE
  localparam bit PERF_WRITE = 1'b1;
`else
  localparam bit PERF_WRITE = 1'b0;
`endif
`ifdef Q3A_PERF_STORED_READ
  localparam int PERF_BURST_BEATS = 4;
  localparam int PERF_ADDRESS_COUNT = 1;
`else
`ifdef Q3A_PERF_LONG_READ
  localparam int PERF_BURST_BEATS = 4;
`else
  localparam int PERF_BURST_BEATS = 2;
`endif
  localparam int PERF_ADDRESS_COUNT = 2;
`endif
  localparam int PERF_SIZE = $clog2(LPARA_STRB_W);
  localparam logic [PARA_ADDR_W-1:0] PERF_ADDR0 = PARA_ADDR_W'(32'h100);
  localparam logic [PARA_ADDR_W-1:0] PERF_ADDR1 = PARA_ADDR_W'(32'h200);
  localparam logic [PARA_DATA_W-1:0] PERF_DATA = PARA_DATA_W'(32'h54a0_0000);
  logic perf_online, perf_d_valid;
  logic [PARA_TL_SRC_W-1:0] perf_d_tag;
  logic [PARA_DATA_W-1:0] perf_d_data;
  logic [1:0] perf_addresses;
  logic [2:0] perf_write_beats;
  logic [5:0] perf_due;
  wire perf_address_valid, perf_w_valid, perf_ar_or_aw, perf_w, perf_a, perf_start;
  wire [PARA_ADDR_W-1:0] perf_address, perf_expected_a, perf_expected_r_addr;
  wire perf_ready, perf_expected_a_valid, perf_expected_r_valid, perf_expected_b_valid;
  assign perf_address_valid = perf_online && perf_addresses < PERF_ADDRESS_COUNT;
  assign perf_w_valid = PERF_WRITE && perf_online && perf_write_beats < 4;
  assign perf_address = perf_addresses == 0 ? PERF_ADDR0 : PERF_ADDR1;
  assign perf_ar_or_aw = PERF_WRITE ? (i_axi_awvalid && o_axi_awready) :
                                        (i_axi_arvalid && o_axi_arready);
  assign perf_w = i_axi_wvalid && o_axi_wready;
  assign perf_ready = PERF_WRITE ? (o_axi_awready && o_axi_wready) : o_axi_arready;
  assign perf_a = o_tl_a_valid && i_tl_a_ready;
  assign perf_start = perf_online && perf_addresses == 0 && perf_ar_or_aw &&
                      (!PERF_WRITE || perf_w);
  always_ff @(posedge i_clk_main or negedge i_rst_n_main) begin
    if (!i_rst_n_main) begin
      perf_online <= 1'b0;
      perf_d_valid <= 1'b0;
      perf_d_tag <= '0;
      perf_d_data <= '0;
      perf_addresses <= '0;
      perf_write_beats <= '0;
      perf_due <= '0;
    end else begin
      perf_online <= 1'b1;
      perf_d_valid <= perf_a;
      if (perf_a) begin
        perf_d_tag <= o_tl_a_src;
        perf_d_data <= PERF_DATA | PARA_DATA_W'(o_tl_a_addr);
      end
      if (perf_ar_or_aw) perf_addresses <= perf_addresses + 2'd1;
      if (perf_w) perf_write_beats <= perf_write_beats + 3'd1;
      perf_due <= {perf_due[4:0], perf_start};
    end
  end
`ifndef Q3A_PERF_LOCAL_STORAGE_PROOF
  as_perf_manager_and_receivers: assume property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    i_tl_a_ready && i_axi_rready && i_axi_bready &&
    (i_axi_arvalid == (!PERF_WRITE && perf_address_valid)) &&
    (i_axi_awvalid == (PERF_WRITE && perf_address_valid)) &&
    (i_axi_wvalid == perf_w_valid) &&
    (!i_axi_arvalid || (i_axi_arburst == 2'b01 && i_axi_arlen == PERF_BURST_BEATS - 1 &&
      i_axi_arsize == PERF_SIZE && i_axi_arid == '0 && i_axi_araddr == perf_address)) &&
    (!i_axi_awvalid || (i_axi_awburst == 2'b01 && i_axi_awlen == 1 &&
      i_axi_awsize == PERF_SIZE && i_axi_awid == '0 && i_axi_awaddr == perf_address)) &&
    (!i_axi_wvalid || ((&i_axi_wstrb) && i_axi_wlast == perf_write_beats[0] &&
      i_axi_wdata == PERF_DATA)));
`endif
`ifdef Q3A_PERF_STORED_READ
  logic [2:0] perf_sent_count, perf_answer_count;
  logic [3:0][PARA_TL_SRC_W-1:0] perf_sent_tag;
  logic [4:0] perf_reordered_head;
  wire [1:0] perf_reverse_index;
  wire [PARA_DATA_W-1:0] perf_reverse_payload;
  assign perf_reverse_index = 2'd3 - perf_answer_count[1:0];
  assign perf_reverse_payload = PERF_DATA | PARA_DATA_W'(PERF_ADDR0 +
      PARA_ADDR_W'(perf_reverse_index) * PARA_ADDR_W'(LPARA_STRB_W));
  always_ff @(posedge i_clk_main or negedge i_rst_n_main) begin
    if (!i_rst_n_main) begin
      perf_sent_count <= '0;
      perf_answer_count <= '0;
      perf_reordered_head <= '0;
    end else begin
      if (perf_a && perf_sent_count < 4) perf_sent_count <= perf_sent_count + 3'd1;
      if (i_tl_d_valid && o_tl_d_ready) perf_answer_count <= perf_answer_count + 3'd1;
      perf_reordered_head <= {perf_reordered_head[3:0], i_tl_d_valid && o_tl_d_ready &&
          perf_answer_count == 3};
    end
  end
  for (genvar beat = 0; beat < 4; beat = beat + 1) begin : g_perf_sent_tag
    always_ff @(posedge i_clk_main or negedge i_rst_n_main) begin
      if (!i_rst_n_main) perf_sent_tag[beat] <= '0;
      else if (perf_a && perf_sent_count == beat) perf_sent_tag[beat] <= o_tl_a_src;
    end
  end
`ifndef Q3A_PERF_LOCAL_STORAGE_PROOF
  as_perf_reverse_read_device: assume property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    i_tl_d_valid == (perf_sent_count == 4 && perf_answer_count < 4) &&
    (!i_tl_d_valid || (!i_tl_d_err && i_tl_d_opcode == 3'h1 &&
     i_tl_d_src == perf_sent_tag[perf_reverse_index] && i_tl_d_data == perf_reverse_payload)));
`endif
  wire perf_stored_expected_valid;
  wire [PARA_ADDR_W-1:0] perf_stored_expected_addr;
  assign perf_stored_expected_valid = perf_reordered_head[0] || (|perf_reordered_head[4:2]);
  assign perf_stored_expected_addr = PERF_ADDR0 + (perf_reordered_head[0] ? 0 :
      perf_reordered_head[2] ? 1 : perf_reordered_head[3] ? 2 : 3) * PARA_ADDR_W'(LPARA_STRB_W);
  as_perf_stored_read_prefetch_latency: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    o_axi_rvalid == perf_stored_expected_valid &&
    (!perf_stored_expected_valid || (o_axi_rid == '0 && o_axi_rresp == 0 &&
     o_axi_rlast == perf_reordered_head[4] &&
     o_axi_rdata == (PERF_DATA | PARA_DATA_W'(perf_stored_expected_addr)))));
  // Track physical storage reads through the prefetch and R registers.
  // This pipeline obligation also allows arbitrary AXI R backpressure.
  logic perf_store_stage_expected, perf_store_output_due;
  logic [PARA_AXI_ID_W+PARA_DATA_W+2:0] perf_store_output_payload;
  wire perf_r_register_free, perf_store_stage_moving, perf_store_pipeline_ok;
  assign perf_r_register_free = !o_axi_rvalid || i_axi_rready;
  assign perf_store_stage_moving = perf_store_stage_expected && perf_r_register_free;
  always_ff @(posedge i_clk_main or negedge i_rst_n_main) begin
    if (!i_rst_n_main) begin
      perf_store_stage_expected <= 1'b0;
      perf_store_output_due <= 1'b0;
      perf_store_output_payload <= '0;
    end else begin
      perf_store_stage_expected <= dut.w_store_rd_en ||
          (perf_store_stage_expected && !perf_r_register_free);
      perf_store_output_due <= perf_store_stage_moving;
      if (perf_store_stage_moving)
        perf_store_output_payload <= {dut.u_rd_rob.reg_pf_id,
            dut.u_rd_rob.reg_pf_err ? {PARA_DATA_W{1'b0}} : dut.w_store_rd_data,
            dut.u_rd_rob.reg_pf_err, 1'b0, dut.u_rd_rob.reg_pf_last};
    end
  end
  assign perf_store_pipeline_ok =
      (!perf_store_stage_expected || (dut.u_rd_rob.reg_pf_valid && !dut.u_rd_rob.reg_pf_gen)) &&
      (!perf_store_output_due ||
       (o_axi_rvalid && {o_axi_rid, o_axi_rdata, o_axi_rresp, o_axi_rlast} == perf_store_output_payload));
  as_perf_storage_pipeline_output: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    perf_store_pipeline_ok);
  c_perf_stored_read_sliding_prefetch: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    perf_reordered_head[4] && o_axi_rvalid && i_axi_rready && o_axi_rlast && o_axi_rresp == 0);
`else
  as_perf_ideal_device: assume property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    i_tl_d_valid == perf_d_valid &&
    (!i_tl_d_valid || (!i_tl_d_err && i_tl_d_src == perf_d_tag &&
      i_tl_d_opcode == (PERF_WRITE ? 3'h0 : 3'h1) && i_tl_d_data == perf_d_data)));
`ifdef Q3A_PERF_LONG_READ
  // ASM-017: a four-beat second burst cannot bypass the full-depth
  // reservation even though its address has already been accepted.
  wire perf_second_queued, perf_reservation_limited, perf_read_wait_gate;
  logic perf_reservation_seen, perf_bubble_seen;
  assign perf_second_queued = perf_addresses == 2 && !dut.w_rd_pin_valid && dut.w_ar_sk_valid;
  assign perf_reservation_limited = perf_second_queued && dut.u_rd_rob.reg_free_cnt < PARA_NUM_RD;
  assign perf_read_wait_gate = !perf_reservation_limited || !dut.w_rd_req_gnt;
  always_ff @(posedge i_clk_main or negedge i_rst_n_main) begin
    if (!i_rst_n_main) begin
      perf_reservation_seen <= 1'b0;
      perf_bubble_seen <= 1'b0;
    end else begin
      if (perf_reservation_limited) perf_reservation_seen <= 1'b1;
      if (perf_reservation_seen && !o_tl_a_valid && i_tl_a_ready) perf_bubble_seen <= 1'b1;
    end
  end
  as_perf_read_reservation_gap: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    perf_read_wait_gate);
  wire perf_slot_demand_gate;
  assign perf_slot_demand_gate = dut.w_rd_alloc_need <= dut.u_rd_rob.reg_free_cnt ||
      !dut.w_rd_req_gnt;
  as_perf_insufficient_slots_no_read_grant: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    perf_slot_demand_gate);
  c_perf_full_reservation_bubble: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    perf_bubble_seen && perf_a && o_tl_a_opcode == 3'h4 && o_tl_a_addr == PERF_ADDR1);
`else
  assign perf_expected_a_valid = |perf_due[3:0];
  assign perf_expected_r_valid = !PERF_WRITE && (|perf_due[5:2]);
  assign perf_expected_b_valid = PERF_WRITE && (perf_due[3] || perf_due[5]);
  assign perf_expected_a = perf_due[0] ? PERF_ADDR0 :
      perf_due[1] ? (PERF_ADDR0 + PARA_ADDR_W'(LPARA_STRB_W)) :
      perf_due[2] ? PERF_ADDR1 : (PERF_ADDR1 + PARA_ADDR_W'(LPARA_STRB_W));
  assign perf_expected_r_addr = perf_due[2] ? PERF_ADDR0 :
      perf_due[3] ? (PERF_ADDR0 + PARA_ADDR_W'(LPARA_STRB_W)) :
      perf_due[4] ? PERF_ADDR1 : (PERF_ADDR1 + PARA_ADDR_W'(LPARA_STRB_W));

  as_perf_first_ingress_ready: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    perf_online && perf_addresses == 0 |-> perf_ready);
  as_perf_four_consecutive_requests: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    o_tl_a_valid == perf_expected_a_valid &&
    (!perf_expected_a_valid || (o_tl_a_addr == perf_expected_a && o_tl_a_size == PERF_SIZE &&
      o_tl_a_opcode == (PERF_WRITE ? 3'h0 : 3'h4))));
  as_perf_device_response_accepted: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    perf_d_valid |-> o_tl_d_ready);
  as_perf_axi_valid_schedule: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    o_axi_rvalid == perf_expected_r_valid && o_axi_bvalid == perf_expected_b_valid);
  as_perf_axi_output_latency: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    o_axi_rvalid == perf_expected_r_valid && o_axi_bvalid == perf_expected_b_valid &&
    (!perf_expected_r_valid || (o_axi_rid == '0 && o_axi_rresp == 2'b00 &&
      o_axi_rlast == (perf_due[3] || perf_due[5]) &&
      o_axi_rdata == (PERF_DATA | PARA_DATA_W'(perf_expected_r_addr)))) &&
    (!perf_expected_b_valid || (o_axi_bid == '0 && o_axi_bresp == 2'b00)));
  c_perf_both_bursts_complete: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    perf_due[5] && (PERF_WRITE ? (o_axi_bvalid && i_axi_bready && o_axi_bresp == 0)
                              : (o_axi_rvalid && i_axi_rready && o_axi_rlast && o_axi_rresp == 0)));
`endif
`endif
`endif
`ifdef Q3A_WRITE_RESPONSE_ACCOUNTING
  // Account for accepted transactions by AXI ID. A burst lives in the AW
  // skid, the active write engine, its final ROB slot, or the B register.
  localparam int OUTSTANDING_WRITE_MAX = PARA_NUM_WR + 4;
  localparam int CREDIT_WIDTH = $clog2(OUTSTANDING_WRITE_MAX + 2);
`ifdef Q3A_WRITE_CREDIT_ID_ONE
  localparam logic [PARA_AXI_ID_W-1:0] WRITE_CREDIT_ID = PARA_AXI_ID_W'(1);
`else
  localparam logic [PARA_AXI_ID_W-1:0] WRITE_CREDIT_ID = '0;
`endif
  logic write_credit_ok, write_b_has_credit;
  logic write_response_accounting_invariant;
  wire [1:0] write_aw_count, write_fsm;
  wire [PARA_NUM_WR-1:0] write_busy, write_last;
  wire write_aw_accept, write_b_accept, write_retire, write_alloc;
  wire [$clog2(PARA_NUM_WR)-1:0] write_ret_slot;
  assign write_aw_count = dut.u_aw_skid.reg_cnt;
  assign write_fsm = dut.u_wr_req.reg_fsm_wr_current_state;
  assign write_busy = dut.u_wr_rob.reg_busy;
  assign write_last = dut.u_wr_rob.reg_last;
  assign write_aw_accept = i_axi_awvalid && o_axi_awready;
  assign write_b_accept = o_axi_bvalid && i_axi_bready;
  assign write_retire = dut.u_wr_rob.w_retire;
  assign write_ret_slot = dut.u_wr_rob.w_ret_slot;
  assign write_alloc = dut.w_wr_alloc_en && dut.w_wr_alloc_ok;

  // These two cuts were proved on the original write ROB with symbolic inputs.
  am_accounting_write_rob_slot_contract: assume property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    (!write_retire || write_busy[write_ret_slot]) &&
    (!write_alloc || !write_busy[dut.w_wr_slot]));

  if (1) begin : g_write_credit
    localparam logic [PARA_AXI_ID_W-1:0] AXI_ID = WRITE_CREDIT_ID;
    logic [CREDIT_WIDTH-1:0] outstanding;
    logic [CREDIT_WIDTH-1:0] occupied;
    logic [PARA_NUM_WR-1:0] final_slot_for_id;
    for (genvar slot = 0; slot < PARA_NUM_WR; slot = slot + 1) begin : g_write_credit_slot
      assign final_slot_for_id[slot] =
          write_busy[slot] && write_last[slot] && dut.u_wr_rob.reg_slot_id[slot] == AXI_ID;
    end
    always_ff @(posedge i_clk_main or negedge i_rst_n_main) begin
      if (!i_rst_n_main) outstanding <= '0;
      else outstanding <= outstanding +
          CREDIT_WIDTH'(write_aw_accept && i_axi_awid == AXI_ID) -
          CREDIT_WIDTH'(write_b_accept && o_axi_bid == AXI_ID);
    end
    always_comb begin
      occupied = CREDIT_WIDTH'(write_aw_count != 0 && dut.u_aw_skid.reg_data_0[PARA_AXI_ID_W-1:0] == AXI_ID) +
                 CREDIT_WIDTH'(write_aw_count == 2 && dut.u_aw_skid.reg_data_1[PARA_AXI_ID_W-1:0] == AXI_ID) +
                 CREDIT_WIDTH'(write_fsm != 0 && dut.u_wr_req.reg_id == AXI_ID) +
                 CREDIT_WIDTH'(o_axi_bvalid && o_axi_bid == AXI_ID);
      for (int slot = 0; slot < PARA_NUM_WR; slot = slot + 1)
        occupied = occupied + CREDIT_WIDTH'(final_slot_for_id[slot]);
    end
    assign write_credit_ok = outstanding == occupied;
    assign write_b_has_credit = !o_axi_bvalid || o_axi_bid != AXI_ID || outstanding != 0;
  end
  assign write_response_accounting_invariant =
      write_aw_count <= 2 && (write_aw_count != 2 || !o_axi_awready) &&
      write_fsm != 3 && write_credit_ok;
  as_write_aw_to_b_credit_conserved: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    write_credit_ok);
  as_write_b_has_accepted_aw_credit: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    write_b_has_credit);

  wire [PARA_AXI_ID_W-1:0] write_retiring_id;
  assign write_retiring_id = dut.u_wr_rob.reg_slot_id[write_ret_slot];

  c_write_b_replaced_on_real_d_completion: cover property (@(posedge i_clk_main)
    disable iff (!i_rst_n_main)
    (o_axi_bvalid && !i_axi_bready)
    ##1 (write_b_accept && write_retire && write_last[write_ret_slot] &&
         dut.u_wr_rob.w_bypass && write_retiring_id != o_axi_bid)
    ##1 (o_axi_bvalid && i_axi_bready &&
         (!i_axi_arvalid || o_axi_arready) && (!i_axi_awvalid || o_axi_awready) &&
         (!i_axi_wvalid || o_axi_wready)));
  c_write_b_accepted_and_replaced: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    write_b_accept && write_retire && write_last[write_ret_slot] &&
    (!i_axi_arvalid || o_axi_arready) && (!i_axi_awvalid || o_axi_awready) &&
    (!i_axi_wvalid || o_axi_wready));
`endif
`ifdef Q3A_D_READY_AUDIT
  wire d_schedule_matches;
  assign d_schedule_matches = u_sva.d_ready_matches_schedule;
  as_channel_d_accepts_without_axi_output_ready: assert property (@(posedge i_clk_main)
    disable iff (!i_rst_n_main)
    (i_tl_d_valid && u_sva.expected_d_ready) |-> (o_tl_d_ready && dut.u_rsp_dec.w_beat));
  c_channel_d_accepts_during_axi_r_stall: cover property (@(posedge i_clk_main)
    disable iff (!i_rst_n_main)
    o_axi_rvalid && !i_axi_rready && i_tl_d_valid && o_tl_d_ready &&
    i_tl_d_src[$clog2(PARA_NUM_RD > PARA_NUM_WR ? PARA_NUM_RD : PARA_NUM_WR)] &&
    !(i_axi_arvalid && !o_axi_arready) && !(i_axi_awvalid && !o_axi_awready) &&
    !(i_axi_wvalid && !o_axi_wready));
  c_channel_d_accepts_during_axi_b_stall: cover property (@(posedge i_clk_main)
    disable iff (!i_rst_n_main)
    o_axi_bvalid && !i_axi_bready && i_tl_d_valid && o_tl_d_ready &&
    !i_tl_d_src[$clog2(PARA_NUM_RD > PARA_NUM_WR ? PARA_NUM_RD : PARA_NUM_WR)] &&
    !(i_axi_arvalid && !o_axi_arready) && !(i_axi_awvalid && !o_axi_awready) &&
    !(i_axi_wvalid && !o_axi_wready));
`endif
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

  // Track the packed word of each accepted AXI address.
  // Direction 0 is read. Direction 1 is write.
  logic [1:0] attr_push, attr_pop;
  logic [1:0][LPARA_AR_W-1:0] attr_in, attr_front, attr_active;
  logic [1:0] attr_queue_ok, attr_burst_ok, attr_skid_offer_ok;
  assign attr_push = {i_axi_awvalid && o_axi_awready, i_axi_arvalid && o_axi_arready};
  assign attr_pop = {dut.w_aw_sk_valid && dut.w_aw_sk_ready, dut.w_ar_sk_valid && dut.w_ar_sk_ready};
  assign attr_in[0] = {i_axi_arprot[2], i_axi_arburst, i_axi_arsize, i_axi_arlen, i_axi_araddr, i_axi_arid};
  assign attr_in[1] = {i_axi_awprot[2], i_axi_awburst, i_axi_awsize, i_axi_awlen, i_axi_awaddr, i_axi_awid};
  for (genvar dir = 0; dir < 2; dir = dir + 1) begin : g_attributes
    logic [1:0] count, impl_count;
    logic [1:0][LPARA_AR_W-1:0] stored;
    logic [LPARA_AR_W-1:0] impl_head, impl_tail, impl_offer;
    logic impl_ready, impl_valid;
    assign impl_count = dir == 0 ? dut.u_ar_skid.reg_cnt : dut.u_aw_skid.reg_cnt;
    assign impl_head = dir == 0 ? dut.u_ar_skid.reg_data_0 : dut.u_aw_skid.reg_data_0;
    assign impl_tail = dir == 0 ? dut.u_ar_skid.reg_data_1 : dut.u_aw_skid.reg_data_1;
    assign impl_ready = dir == 0 ? o_axi_arready : o_axi_awready;
    assign impl_valid = dir == 0 ? dut.w_ar_sk_valid : dut.w_aw_sk_valid;
    assign impl_offer = dir == 0 ? dut.w_ar_sk_data : dut.w_aw_sk_data;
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
        attr_active[dir] <= '0;
      end else begin
        count <= count + 2'(attr_push[dir]) - 2'(attr_pop[dir]);
        if (attr_pop[dir]) begin
          attr_active[dir] <= attr_front[dir];
          if (count == 2) stored[0] <= stored[1];
          else if (count == 1 && attr_push[dir]) stored[0] <= attr_in[dir];
        end else if (attr_push[dir]) begin
          if (count == 0) stored[0] <= attr_in[dir];
          else if (count == 1) stored[1] <= attr_in[dir];
        end
      end
    end
  end
  assign attr_burst_ok[0] = !dut.w_rd_pin_valid ||
      (dut.u_rd_req.reg_id == attr_active[0][PARA_AXI_ID_W-1:0] &&
       (dut.w_rd_alloc_gen || dut.u_rd_req.reg_instr == attr_active[0][LPARA_AR_W-1]));
  assign attr_burst_ok[1] = (!dut.w_wr_pin_valid && !dut.w_wr_alloc_gen) ||
      (dut.u_wr_req.reg_id == attr_active[1][PARA_AXI_ID_W-1:0] &&
       (dut.w_wr_alloc_gen || dut.u_wr_req.reg_instr == attr_active[1][LPARA_AR_W-1]));
  wire attr_instr_at_grant;
  logic [PARA_TL_AUSER_W-1:0] expected_a_user;
  logic attribute_mapping_ok, attribute_invariant;
  assign attr_instr_at_grant = dut.w_rd_req_gnt ?
      (dut.w_rd_pin_valid ? attr_active[0][LPARA_AR_W-1] : attr_front[0][LPARA_AR_W-1]) :
      (dut.w_wr_pin_valid ? attr_active[1][LPARA_AR_W-1] : attr_front[1][LPARA_AR_W-1]);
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

`ifdef Q3A_WRITE_BEAT_ACCOUNTING
  // Track the number of W beats left in the AW at the head of the
  // reference address queue. The reference ignores WLAST.
  logic [8:0] write_beats_left;
  wire [8:0] incoming_write_beats, current_write_beats;
  wire write_w_pop, write_beat_slot, write_beat_real, write_beat_final;
  wire write_beat_fsm_active, write_beat_discarding;
  wire write_beat_sequence_invariant;
  localparam int AWLEN_OFFSET = PARA_ADDR_W + PARA_AXI_ID_W;
  assign incoming_write_beats = {1'b0, attr_front[1][AWLEN_OFFSET +: 8]} + 9'd1;
  assign current_write_beats = write_beats_left == 0 ? incoming_write_beats : write_beats_left;
  assign write_w_pop = dut.w_w_sk_valid && dut.w_w_sk_ready;
  assign write_beat_slot = dut.w_wr_alloc_en && dut.w_wr_alloc_ok;
  assign write_beat_real = write_beat_slot && !dut.w_wr_alloc_gen;
  assign write_beat_final = write_beat_slot && dut.w_wr_alloc_last;
  assign write_beat_fsm_active = dut.u_wr_req.reg_fsm_wr_current_state != 0;
  assign write_beat_discarding = dut.u_wr_req.reg_fsm_wr_current_state == 2;
  always_ff @(posedge i_clk_main or negedge i_rst_n_main) begin
    if (!i_rst_n_main) write_beats_left <= 0;
    else if (attr_pop[1]) write_beats_left <= incoming_write_beats - 9'(write_w_pop);
    else if (write_w_pop) write_beats_left <= write_beats_left - 9'd1;
  end
  assign write_beat_sequence_invariant = attr_queue_ok[1] && attr_skid_offer_ok[1] &&
      attr_burst_ok[1] && dut.u_wr_req.reg_fsm_wr_current_state != 3 &&
      (write_beat_fsm_active == (write_beats_left != 0)) &&
      (!write_beat_fsm_active || write_beats_left == {1'b0, dut.u_wr_req.reg_left} + 9'd1);

  as_write_w_consumption_has_accepted_aw: assert property (@(posedge i_clk_main)
    disable iff (!i_rst_n_main)
    write_w_pop |-> (write_beats_left != 0 || attr_pop[1]) && current_write_beats != 0 &&
        (write_beats_left != 0 || dut.w_aw_sk_valid));
  as_write_final_allocation_counts_awlen: assert property (@(posedge i_clk_main)
    disable iff (!i_rst_n_main)
    write_beat_final == (write_w_pop && current_write_beats == 9'd1));
  as_write_real_allocations_follow_w_consumption: assert property (@(posedge i_clk_main)
    disable iff (!i_rst_n_main)
    write_beat_real == (write_w_pop && !write_beat_discarding) &&
    (!write_beat_real || (dut.w_wr_req_gnt && dut.w_wr_req_valid)));
  as_write_synthetic_only_on_last_discard: assert property (@(posedge i_clk_main)
    disable iff (!i_rst_n_main)
    (write_beat_slot && dut.w_wr_alloc_gen) ==
        (write_w_pop && write_beat_discarding && current_write_beats == 9'd1));
  as_write_slot_id_follows_aw_owner: assert property (@(posedge i_clk_main)
    disable iff (!i_rst_n_main)
    write_beat_slot |-> dut.w_wr_alloc_id ==
        (write_beats_left == 0 ? attr_front[1][PARA_AXI_ID_W-1:0] :
                                attr_active[1][PARA_AXI_ID_W-1:0]));
  wire write_observed_wlast;
  assign write_observed_wlast = dut.w_w_sk_data[LPARA_W_W-1];
  c_write_two_aw_lengths_with_mismatched_wlast: cover property (@(posedge i_clk_main)
    disable iff (!i_rst_n_main)
    (attr_pop[1] && write_beat_real && current_write_beats == 2 &&
      dut.w_wr_alloc_id == '0 && write_observed_wlast)
    ##1 (write_beat_final && write_beat_real && !write_observed_wlast && dut.w_wr_alloc_id == '0)
    ##1 (attr_pop[1] && current_write_beats == 1 && write_beat_final && write_beat_real &&
      write_observed_wlast && dut.w_wr_alloc_id == PARA_AXI_ID_W'(1))
    ##1 (o_tl_a_valid && i_tl_a_ready && (o_tl_a_opcode == 0 || o_tl_a_opcode == 1) &&
      (!i_axi_arvalid || o_axi_arready) && (!i_axi_awvalid || o_axi_awready) &&
      (!i_axi_wvalid || o_axi_wready)));
`endif

`ifdef Q3A_SLOT_A_LINK
  wire real_read_allocation, real_write_allocation, allocation_id_match;
  wire [PARA_AXI_ID_W-1:0] expected_read_allocation_id, expected_write_allocation_id;
  assign expected_read_allocation_id = dut.w_rd_pin_valid ?
      attr_active[0][PARA_AXI_ID_W-1:0] : attr_front[0][PARA_AXI_ID_W-1:0];
  assign expected_write_allocation_id = (dut.w_wr_pin_valid || dut.w_wr_alloc_gen) ?
      attr_active[1][PARA_AXI_ID_W-1:0] : attr_front[1][PARA_AXI_ID_W-1:0];
  assign allocation_id_match =
      (!(dut.w_rd_alloc_en && dut.w_rd_alloc_ok) || dut.w_rd_alloc_id == expected_read_allocation_id) &&
      (!(dut.w_wr_alloc_en && dut.w_wr_alloc_ok) || dut.w_wr_alloc_id == expected_write_allocation_id);
  as_rob_allocations_follow_accepted_axid: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    allocation_id_match);

  wire write_pin_has_context;
  assign write_pin_has_context = !dut.w_wr_pin_valid ||
      (dut.u_wr_rob.reg_ctx_valid[0] && dut.u_wr_rob.reg_ctx_id[0] == dut.w_wr_pin_id) ||
      (dut.u_wr_rob.reg_ctx_valid[1] && dut.u_wr_rob.reg_ctx_id[1] == dut.w_wr_pin_id);
  as_integrated_wr_pin_has_context: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    write_pin_has_context);

  localparam int REFERENCE_TL_DIRECTION = $clog2(PARA_NUM_RD > PARA_NUM_WR ? PARA_NUM_RD : PARA_NUM_WR);
  logic reference_a_valid, reference_a_write, slot_a_link_invariant;
  logic [PARA_TL_SRC_W-1:0] reference_a_tag;
  assign real_read_allocation = dut.w_rd_alloc_en && dut.w_rd_alloc_ok && !dut.w_rd_alloc_gen;
  assign real_write_allocation = dut.w_wr_alloc_en && dut.w_wr_alloc_ok && !dut.w_wr_alloc_gen;
  always_ff @(posedge i_clk_main or negedge i_rst_n_main) begin
    if (!i_rst_n_main) begin
      reference_a_valid <= 1'b0;
      reference_a_write <= 1'b0;
      reference_a_tag <= '0;
    end else if (real_read_allocation || real_write_allocation) begin
      reference_a_valid <= 1'b1;
      reference_a_write <= real_write_allocation;
      reference_a_tag <= real_write_allocation ?
          (PARA_TL_SRC_W'(dut.w_wr_slot) | (PARA_TL_SRC_W'(1) << REFERENCE_TL_DIRECTION)) :
          PARA_TL_SRC_W'(dut.w_rd_slot);
    end else if (i_tl_a_ready) begin
      reference_a_valid <= 1'b0;
    end
  end
  assign slot_a_link_invariant = o_tl_a_valid == reference_a_valid &&
      (!reference_a_valid || (o_tl_a_src == reference_a_tag &&
        (reference_a_write ? (o_tl_a_opcode == 3'h0 || o_tl_a_opcode == 3'h1) : o_tl_a_opcode == 3'h4)));
  as_real_allocations_preserve_tl_a_order: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    slot_a_link_invariant && !(real_read_allocation && real_write_allocation) &&
    ((!reference_a_valid || i_tl_a_ready) || (!real_read_allocation && !real_write_allocation)));
`endif

`ifdef Q3A_TAG_LIFECYCLE
  localparam int ACTIVE_TAGS = PARA_NUM_RD + PARA_NUM_WR;
  logic [ACTIVE_TAGS-1:0] reserved_a_tag, issued_tag_live, rtl_pending_tags, complete_tag, d_tag_match;
  logic [ACTIVE_TAGS-1:0] new_pending_allocation, expected_pending_after_edge, rtl_pending_after_edge;
  logic [PARA_NUM_RD-1:0] lifecycle_rd_busy;
  logic [PARA_NUM_WR-1:0] lifecycle_wr_busy;
  logic tag_lifecycle_invariant;
  assign lifecycle_rd_busy = dut.u_rd_rob.reg_busy;
  assign lifecycle_wr_busy = dut.u_wr_rob.reg_busy;
  assign issued_tag_live = u_sva.tag_live;
  assign rtl_pending_tags = {dut.u_wr_rob.reg_pend, dut.u_rd_rob.reg_pend};
  assign rtl_pending_after_edge = {dut.u_wr_rob.w_pend_nxt, dut.u_rd_rob.w_pend_nxt};
  for (genvar index = 0; index < ACTIVE_TAGS; index = index + 1) begin : g_life
    localparam bit IS_WRITE = index >= PARA_NUM_RD;
    localparam int SLOT = IS_WRITE ? index - PARA_NUM_RD : index;
    localparam logic [PARA_TL_SRC_W-1:0] TAG =
        PARA_TL_SRC_W'(SLOT | (IS_WRITE ? (1 << REFERENCE_TL_DIRECTION) : 0));
    assign reserved_a_tag[index] = reference_a_valid && reference_a_tag == TAG;
    assign d_tag_match[index] = i_tl_d_src == TAG;
    assign complete_tag[index] = rtl_pending_tags[index] &&
        (IS_WRITE ? (dut.w_wr_cmp_valid && dut.w_wr_cmp_idx == SLOT)
                  : (dut.w_rd_cmp_valid && dut.w_rd_cmp_idx == SLOT));
    assign new_pending_allocation[index] = IS_WRITE ?
        (real_write_allocation && dut.w_wr_slot == SLOT) :
        (real_read_allocation && dut.w_rd_slot == SLOT);
    assign expected_pending_after_edge[index] = (rtl_pending_tags[index] && !complete_tag[index]) ||
        new_pending_allocation[index];
  end
  // This cut is discharged on the original read/write ROBs using
  // as_rob_tag_allocator_contract and the integrated read-demand range.
  am_proved_slot_allocator_contract: assume property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    (rtl_pending_tags & ~{lifecycle_wr_busy, lifecycle_rd_busy}) == '0 &&
    (!(dut.w_rd_alloc_en && dut.w_rd_alloc_ok) || !lifecycle_rd_busy[dut.w_rd_slot]) &&
    (!(dut.w_wr_alloc_en && dut.w_wr_alloc_ok) || !lifecycle_wr_busy[dut.w_wr_slot]));

  assign tag_lifecycle_invariant = slot_a_link_invariant &&
      (!reference_a_valid || ((|reserved_a_tag) &&
        reference_a_tag[REFERENCE_TL_DIRECTION] == reference_a_write)) &&
      rtl_pending_tags == (issued_tag_live | reserved_a_tag) &&
      (issued_tag_live & reserved_a_tag) == '0;
  as_tag_pending_is_reserved_or_issued: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    tag_lifecycle_invariant);
  as_bridge_a_never_reuses_live_tag: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    o_tl_a_valid |-> (|reserved_a_tag) && (reserved_a_tag & issued_tag_live) == '0);
  as_bridge_d_clears_exactly_its_issued_tag: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    complete_tag == ((i_tl_d_valid && o_tl_d_ready) ? (d_tag_match & issued_tag_live) : '0) &&
    rtl_pending_after_edge == expected_pending_after_edge);
  // Under the legal-device contract no accepted D beat sets either
  // classification pulse. Device-reported d_error remains unrestricted.
  logic tag_response_event_invariant;
  assign tag_response_event_invariant = tag_lifecycle_invariant &&
      !o_evt_orphan_resp && !o_evt_bad_resp;
  as_legal_d_epoch_has_no_classification_fault: assert property (@(posedge i_clk_main)
    disable iff (!i_rst_n_main) !o_evt_orphan_resp && !o_evt_bad_resp);
`ifdef Q3A_WRITE_ERROR_LINEAGE
  // Derive write error tokens from accepted TileLink D beats (or synthetic
  // allocation), then send each token through the retiring slot's burst.
  localparam int WR_LINEAGE_SLOT_W = $clog2(PARA_NUM_WR);
  logic [PARA_NUM_WR-1:0] write_external_done, write_external_error, write_external_last;
  logic [PARA_NUM_WR-1:0][PARA_AXI_ID_W-1:0] write_external_owner;
  wire [PARA_NUM_WR-1:0] write_external_d_fire, write_external_slot_matches;
  wire write_external_d_error;
  assign write_external_d_error = i_tl_d_err || i_tl_d_opcode != 3'h0;
  for (genvar slot = 0; slot < PARA_NUM_WR; slot = slot + 1) begin : g_write_error_lineage
    assign write_external_d_fire[slot] = i_tl_d_valid && o_tl_d_ready &&
        d_tag_match[PARA_NUM_RD + slot] && issued_tag_live[PARA_NUM_RD + slot];
    assign write_external_slot_matches[slot] = !lifecycle_wr_busy[slot] ||
        (dut.u_wr_rob.reg_done[slot] == write_external_done[slot] &&
         (!write_external_done[slot] || dut.u_wr_rob.reg_err[slot] == write_external_error[slot]) &&
         dut.u_wr_rob.reg_last[slot] == write_external_last[slot] &&
         dut.u_wr_rob.reg_slot_id[slot] == write_external_owner[slot]);
    always_ff @(posedge i_clk_main or negedge i_rst_n_main) begin
      if (!i_rst_n_main) begin
        write_external_done[slot] <= 1'b0;
        write_external_error[slot] <= 1'b0;
        write_external_last[slot] <= 1'b0;
        write_external_owner[slot] <= '0;
      end else if (dut.w_wr_alloc_en && dut.w_wr_alloc_ok && dut.w_wr_slot == slot) begin
        write_external_done[slot] <= dut.w_wr_alloc_gen;
        write_external_error[slot] <= dut.w_wr_alloc_gen;
        write_external_last[slot] <= dut.w_wr_alloc_last;
        write_external_owner[slot] <= dut.w_wr_alloc_id;
      end else if (write_external_d_fire[slot]) begin
        write_external_done[slot] <= 1'b1;
        write_external_error[slot] <= write_external_d_error;
      end
    end
  end

  wire [WR_LINEAGE_SLOT_W-1:0] write_external_ret_slot;
  wire [PARA_NUM_ID_WR-1:0] write_external_ret_ctx;
  wire write_external_retire, write_external_terminal, write_external_ret_error, write_external_bypass;
  logic [PARA_NUM_ID_WR-1:0] write_external_ctx_error;
  logic write_external_bvalid, write_external_b_error;
  logic [PARA_AXI_ID_W-1:0] write_external_bid;
  assign write_external_ret_slot = dut.u_wr_rob.w_ret_slot;
  assign write_external_ret_ctx = dut.u_wr_rob.w_ret_ctx;
  assign write_external_retire = dut.u_wr_rob.w_retire;
  assign write_external_bypass = dut.u_wr_rob.w_bypass;
  assign write_external_terminal = write_external_retire && write_external_last[write_external_ret_slot];
  assign write_external_ret_error = (|(write_external_ret_ctx & write_external_ctx_error)) ||
      (write_external_bypass ? write_external_d_error : write_external_error[write_external_ret_slot]);
  for (genvar ctx = 0; ctx < PARA_NUM_ID_WR; ctx = ctx + 1) begin : g_write_external_ctx
    always_ff @(posedge i_clk_main or negedge i_rst_n_main) begin
      if (!i_rst_n_main) write_external_ctx_error[ctx] <= 1'b0;
      else if (!dut.u_wr_rob.reg_ctx_valid[ctx]) write_external_ctx_error[ctx] <= 1'b0;
      else if (write_external_retire && write_external_ret_ctx[ctx])
        write_external_ctx_error[ctx] <= !write_external_terminal && write_external_ret_error;
    end
  end
  always_ff @(posedge i_clk_main or negedge i_rst_n_main) begin
    if (!i_rst_n_main) begin
      write_external_bvalid <= 1'b0;
      write_external_bid <= '0;
      write_external_b_error <= 1'b0;
    end else begin
      write_external_bvalid <= write_external_terminal || (write_external_bvalid && !i_axi_bready);
      if (write_external_terminal) begin
        write_external_bid <= write_external_owner[write_external_ret_slot];
        write_external_b_error <= write_external_ret_error;
      end
    end
  end
  wire write_b_lineage_invariant;
  assign write_b_lineage_invariant = tag_lifecycle_invariant && (&write_external_slot_matches) &&
      ((write_external_ctx_error ^ dut.u_wr_rob.reg_ctx_err) & dut.u_wr_rob.reg_ctx_valid) == '0 &&
      o_axi_bvalid == write_external_bvalid &&
      (!write_external_bvalid || (o_axi_bid == write_external_bid &&
                                 o_axi_bresp == {write_external_b_error, 1'b0}));

  // Retirement of a busy slot is independently certified in the standalone
  // write ROB with the same slot and ID configuration and symbolic inputs.
  am_write_lineage_retirement_busy: assume property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    !write_external_retire || lifecycle_wr_busy[write_external_ret_slot]);
  as_write_retirement_bypass_matches_external_d: assert property (@(posedge i_clk_main)
    disable iff (!i_rst_n_main)
    write_external_bypass |-> write_external_d_fire[write_external_ret_slot]);
  as_write_b_response_matches_external_completions: assert property (@(posedge i_clk_main)
    disable iff (!i_rst_n_main)
    write_b_lineage_invariant);
`endif
  wire tag_life_closed;
  assign tag_life_closed = (!i_axi_awvalid || o_axi_awready) &&
      (!i_axi_wvalid || o_axi_wready) && (!i_axi_arvalid || o_axi_arready);
  c_legal_read_d_error_without_classification: cover property (@(posedge i_clk_main)
    disable iff (!i_rst_n_main)
    (i_tl_d_valid && o_tl_d_ready && i_tl_d_err && !i_tl_d_src[REFERENCE_TL_DIRECTION] &&
     i_tl_d_opcode == 3'h1 && (|(d_tag_match & issued_tag_live)))
    ##1 (tag_life_closed && !o_evt_orphan_resp && !o_evt_bad_resp));
  c_legal_write_d_error_without_classification: cover property (@(posedge i_clk_main)
    disable iff (!i_rst_n_main)
    (i_tl_d_valid && o_tl_d_ready && i_tl_d_err && i_tl_d_src[REFERENCE_TL_DIRECTION] &&
     i_tl_d_opcode == 3'h0 && (|(d_tag_match & issued_tag_live)))
    ##1 (tag_life_closed && !o_evt_orphan_resp && !o_evt_bad_resp));
  c_write_a_and_read_d_overlap: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    o_tl_a_valid && i_tl_a_ready && reference_a_write && i_tl_d_valid && o_tl_d_ready &&
    !i_tl_d_src[REFERENCE_TL_DIRECTION] && tag_life_closed);
  c_read_a_and_write_d_overlap: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    o_tl_a_valid && i_tl_a_ready && !reference_a_write && i_tl_d_valid && o_tl_d_ready &&
    i_tl_d_src[REFERENCE_TL_DIRECTION] && tag_life_closed);
  c_reserved_a_waits_then_issues: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    (reference_a_valid && !i_tl_a_ready && (|reserved_a_tag))
    ##1 (reference_a_valid && i_tl_a_ready && tag_life_closed));
`endif

`ifdef Q3A_BURST_TRANSPORT
  wire address_fifo_invariant;
  assign address_fifo_invariant = (&attr_queue_ok) && (&attr_skid_offer_ok);
  as_address_skids_match_accepted_axi: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    address_fifo_invariant);

  localparam int GEOMETRY_W = PARA_ADDR_W + LPARA_SIZE_W + LPARA_STRB_W;
  logic [GEOMETRY_W-1:0] registered_expected_geometry;
  logic geometry_transport_invariant;
  always_ff @(posedge i_clk_main or negedge i_rst_n_main) begin
    if (!i_rst_n_main) registered_expected_geometry <= '0;
    else if (real_read_allocation) registered_expected_geometry <=
        {dut.w_rd_req_addr, dut.w_rd_req_size, dut.w_rd_req_mask};
    else if (real_write_allocation) registered_expected_geometry <=
        {dut.w_wr_req_addr, dut.w_wr_req_size, dut.w_wr_req_mask};
  end
  assign geometry_transport_invariant = slot_a_link_invariant &&
      (!reference_a_valid || {o_tl_a_addr, o_tl_a_size, o_tl_a_mask} == registered_expected_geometry);
  as_tl_a_uses_granted_beat_geometry: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    geometry_transport_invariant);
`endif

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

`ifdef Q3A_WRITE_BEAT_ACCOUNTING
  wire write_w_queue_invariant;
  assign write_w_queue_invariant = w_ref_queue_ok &&
      (w_ref_count != 0 || !w_ref_pop || w_ref_push);
  as_w_engine_consumes_accepted_fifo_word: assert property (@(posedge i_clk_main)
    disable iff (!i_rst_n_main)
    write_w_pop |-> (w_ref_count != 0 || w_ref_push) &&
      dut.w_w_sk_data == w_ref_word);
`endif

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
