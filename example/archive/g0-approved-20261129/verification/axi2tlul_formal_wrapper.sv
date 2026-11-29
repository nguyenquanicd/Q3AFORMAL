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
    .PARA_STORE_MACRO(PARA_STORE_MACRO)
  ) dut (.*);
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
    .PARA_STORE_MACRO(PARA_STORE_MACRO)
  ) u_sva (.*);
endmodule
