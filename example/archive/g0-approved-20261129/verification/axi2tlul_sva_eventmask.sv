// Verification-only checker. DUT RTL is instantiated separately and remains unchanged.
module axi2tlul_sva_checker #(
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
  input wire                       o_axi_awready,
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
  input wire                       o_axi_wready,
  input  wire  [PARA_DATA_W-1:0]     i_axi_wdata,
  input  wire  [LPARA_STRB_W-1:0]    i_axi_wstrb,
  input  wire                        i_axi_wlast,

  // AXI4 write response channel
  input wire                       o_axi_bvalid,
  input  wire                        i_axi_bready,
  input wire [PARA_AXI_ID_W-1:0]   o_axi_bid,
  input wire [1:0]                 o_axi_bresp,

  // AXI4 read address channel
  input  wire                        i_axi_arvalid,
  input wire                       o_axi_arready,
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
  input wire                       o_axi_rvalid,
  input  wire                        i_axi_rready,
  input wire [PARA_AXI_ID_W-1:0]   o_axi_rid,
  input wire [PARA_DATA_W-1:0]     o_axi_rdata,
  input wire [1:0]                 o_axi_rresp,
  input wire                       o_axi_rlast,

  // TL-UL request channel A
  input wire                       o_tl_a_valid,
  input  wire                        i_tl_a_ready,
  input wire [2:0]                 o_tl_a_opcode,
  input wire [2:0]                 o_tl_a_param,
  input wire [LPARA_SIZE_W-1:0]    o_tl_a_size,
  input wire [PARA_TL_SRC_W-1:0]   o_tl_a_src,
  input wire [PARA_ADDR_W-1:0]     o_tl_a_addr,
  input wire [LPARA_STRB_W-1:0]    o_tl_a_mask,
  input wire [PARA_DATA_W-1:0]     o_tl_a_data,
  input wire [PARA_TL_AUSER_W-1:0] o_tl_a_user,

  // TL-UL response channel D
  input  wire                        i_tl_d_valid,
  input wire                       o_tl_d_ready,
  input  wire  [2:0]                 i_tl_d_opcode,
  input  wire  [2:0]                 i_tl_d_param,
  input  wire  [LPARA_SIZE_W-1:0]    i_tl_d_size,
  input  wire  [PARA_TL_SRC_W-1:0]   i_tl_d_src,
  input  wire  [PARA_TL_SINK_W-1:0]  i_tl_d_sink,
  input  wire  [PARA_DATA_W-1:0]     i_tl_d_data,
  input  wire  [PARA_TL_DUSER_W-1:0] i_tl_d_user,
  input  wire                        i_tl_d_err,

  // Status pulses
  input wire                       o_evt_orphan_resp,
  input wire                       o_evt_bad_resp,
  input wire                       o_evt_axi_err_rd,
  input wire                       o_evt_axi_err_wr
);
// AI-GENERATED FORMAL CHECKS. Authored from the approved bridge specification,
// not copied from the DUT. RTL and verification source sets remain separate.
// Scope: one positive-edge clock, CFG-FORMAL (32-bit data, 4 slots/direction,
// 2 AXI IDs), Q3AFORMAL's documented SystemVerilog Assertions (SVA) subset.
// No asynchronous reset semantics, unbounded liveness, or all-parameter claim.

// Environment assumptions: each AXI Manager holds VALID and payload through a
// stall; reset may abort an in-flight channel. Assumptions are independent per
// AXI channel and do not constrain the TL-UL device, so malformed D responses
// remain available for explicit fault checks in future checker properties.
as_axi_aw_stable: assume property (@(posedge i_clk_main)
    i_rst_n_main &&
    i_axi_awvalid &&
    !o_axi_awready |=>
    !i_rst_n_main ||
    (i_axi_awvalid &&
     {i_axi_awid,
      i_axi_awaddr,
      i_axi_awlen,
      i_axi_awsize,
      i_axi_awburst,
      i_axi_awlock,
      i_axi_awcache,
      i_axi_awprot,
      i_axi_awqos,
      i_axi_awregion} ==
     $past({i_axi_awid,
            i_axi_awaddr,
            i_axi_awlen,
            i_axi_awsize,
            i_axi_awburst,
            i_axi_awlock,
            i_axi_awcache,
            i_axi_awprot,
            i_axi_awqos,
            i_axi_awregion})));

as_axi_w_stable: assume property (@(posedge i_clk_main)
    i_rst_n_main &&
    i_axi_wvalid &&
    !o_axi_wready |=>
    !i_rst_n_main ||
    (i_axi_wvalid &&
     {i_axi_wdata,
      i_axi_wstrb,
      i_axi_wlast} ==
     $past({i_axi_wdata,
            i_axi_wstrb,
            i_axi_wlast})));

as_axi_ar_stable: assume property (@(posedge i_clk_main)
    i_rst_n_main &&
    i_axi_arvalid &&
    !o_axi_arready |=>
    !i_rst_n_main ||
    (i_axi_arvalid &&
     {i_axi_arid,
      i_axi_araddr,
      i_axi_arlen,
      i_axi_arsize,
      i_axi_arburst,
      i_axi_arlock,
      i_axi_arcache,
      i_axi_arprot,
      i_axi_arqos,
      i_axi_arregion} ==
     $past({i_axi_arid,
            i_axi_araddr,
            i_axi_arlen,
            i_axi_arsize,
            i_axi_arburst,
            i_axi_arlock,
            i_axi_arcache,
            i_axi_arprot,
            i_axi_arqos,
            i_axi_arregion})));

// AXI4 channel response stability: VALID and all response payload fields hold
// while READY is low, unless reset aborts the transfer (REQ-IF-001).
as_axi_r_stable: assert property (@(posedge i_clk_main)
    i_rst_n_main &&
    o_axi_rvalid &&
    !i_axi_rready |=>
    !i_rst_n_main ||
    (o_axi_rvalid &&
     {o_axi_rid,
      o_axi_rdata,
      o_axi_rresp,
      o_axi_rlast} ==
     $past({o_axi_rid,
            o_axi_rdata,
            o_axi_rresp,
            o_axi_rlast})));

as_axi_b_stable: assert property (@(posedge i_clk_main)
    i_rst_n_main &&
    o_axi_bvalid &&
    !i_axi_bready |=>
    !i_rst_n_main ||
    (o_axi_bvalid &&
     {o_axi_bid,
      o_axi_bresp} ==
     $past({o_axi_bid,
            o_axi_bresp})));

// TL-UL A must hold VALID and every payload field under backpressure
// (REQ-IF-004). Split predicates keep each bit-vector expression <= 64 bits.
as_tl_a_valid_stable: assert property (@(posedge i_clk_main)
    i_rst_n_main &&
    o_tl_a_valid &&
    !i_tl_a_ready |=>
    !i_rst_n_main ||
    o_tl_a_valid);
as_tl_a_opcode_stable: assert property (@(posedge i_clk_main)
    i_rst_n_main && o_tl_a_valid &&
    !i_tl_a_ready |=>
    !i_rst_n_main ||
    o_tl_a_opcode == $past(o_tl_a_opcode));
as_tl_a_param_stable: assert property (@(posedge i_clk_main)
    i_rst_n_main && o_tl_a_valid &&
    !i_tl_a_ready |=>
    !i_rst_n_main ||
    o_tl_a_param == $past(o_tl_a_param));
as_tl_a_size_stable: assert property (@(posedge i_clk_main)
    i_rst_n_main && o_tl_a_valid &&
    !i_tl_a_ready |=>
    !i_rst_n_main ||
    o_tl_a_size == $past(o_tl_a_size));
as_tl_a_src_stable: assert property (@(posedge i_clk_main)
    i_rst_n_main && o_tl_a_valid &&
    !i_tl_a_ready |=>
    !i_rst_n_main ||
    o_tl_a_src == $past(o_tl_a_src));
as_tl_a_addr_stable: assert property (@(posedge i_clk_main)
    i_rst_n_main && o_tl_a_valid &&
    !i_tl_a_ready |=>
    !i_rst_n_main ||
    o_tl_a_addr == $past(o_tl_a_addr));
as_tl_a_mask_stable: assert property (@(posedge i_clk_main)
    i_rst_n_main && o_tl_a_valid &&
    !i_tl_a_ready |=>
    !i_rst_n_main ||
    o_tl_a_mask == $past(o_tl_a_mask));
as_tl_a_data_stable: assert property (@(posedge i_clk_main)
    i_rst_n_main && o_tl_a_valid &&
    !i_tl_a_ready |=>
    !i_rst_n_main ||
    o_tl_a_data == $past(o_tl_a_data));
as_tl_a_user_stable: assert property (@(posedge i_clk_main)
    i_rst_n_main && o_tl_a_valid &&
    !i_tl_a_ready |=>
    !i_rst_n_main ||
    o_tl_a_user == $past(o_tl_a_user));

// Specification-grounded channel encodings and TL-UL request contract.
as_axi_response_encoding: assert property (@(posedge i_clk_main)
    i_rst_n_main &&
    ((!o_axi_rvalid ||
      o_axi_rresp[0] == 1'b0) &&
     (!o_axi_bvalid ||
      o_axi_bresp[0] == 1'b0)));
as_tl_a_opcode_param: assert property (@(posedge i_clk_main)
    i_rst_n_main && o_tl_a_valid |->
    ((o_tl_a_opcode == 3'h4 ||
      o_tl_a_opcode == 3'h0 ||
      o_tl_a_opcode == 3'h1) &&
     o_tl_a_param == 3'h0));
as_tl_get_blanked_data: assert property (@(posedge i_clk_main)
    i_rst_n_main && o_tl_a_valid &&
    o_tl_a_opcode == 3'h4 |->
    o_tl_a_data == 32'hFFFF_FFFF);
as_tl_user_encoding: assert property (@(posedge i_clk_main)
    i_rst_n_main && o_tl_a_valid |->
    ((o_tl_a_user[17:14] == 4'h6 ||
      o_tl_a_user[17:14] == 4'h9) &&
     o_tl_a_user[13:7] == 7'h7F &&
     o_tl_a_user[6:0] == 7'h7F));
as_tl_size_alignment: assert property (@(posedge i_clk_main)
    i_rst_n_main && o_tl_a_valid |->
    (o_tl_a_size <= 2 &&
     (o_tl_a_size != 1 ||
      o_tl_a_addr[0] == 1'b0) &&
     (o_tl_a_size != 2 ||
      o_tl_a_addr[1:0] == 2'b00)));
as_tl_get_mask: assert property (@(posedge i_clk_main)
    i_rst_n_main && o_tl_a_valid &&
    o_tl_a_opcode == 3'h4 |->
    ((o_tl_a_size == 0 &&
      ((o_tl_a_addr[1:0] == 0 && o_tl_a_mask == 4'b0001) ||
       (o_tl_a_addr[1:0] == 1 && o_tl_a_mask == 4'b0010) ||
       (o_tl_a_addr[1:0] == 2 && o_tl_a_mask == 4'b0100) ||
       (o_tl_a_addr[1:0] == 3 && o_tl_a_mask == 4'b1000))) ||
     (o_tl_a_size == 1 &&
      ((o_tl_a_addr[1:0] == 0 && o_tl_a_mask == 4'b0011) ||
       (o_tl_a_addr[1:0] == 2 && o_tl_a_mask == 4'b1100))) ||
     (o_tl_a_size == 2 &&
      o_tl_a_mask == 4'b1111)));
as_tl_put_mask_opcode: assert property (@(posedge i_clk_main)
    i_rst_n_main && o_tl_a_valid &&
    (o_tl_a_opcode == 3'h0 ||
     o_tl_a_opcode == 3'h1) |->
    ((o_tl_a_size == 0 &&
      ((o_tl_a_addr[1:0] == 0 &&
        (o_tl_a_mask == 4'b0001 || o_tl_a_mask == 0)) ||
       (o_tl_a_addr[1:0] == 1 &&
        (o_tl_a_mask == 4'b0010 || o_tl_a_mask == 0)) ||
       (o_tl_a_addr[1:0] == 2 &&
        (o_tl_a_mask == 4'b0100 || o_tl_a_mask == 0)) ||
       (o_tl_a_addr[1:0] == 3 &&
        (o_tl_a_mask == 4'b1000 || o_tl_a_mask == 0)))) ||
     (o_tl_a_size == 1 &&
      ((o_tl_a_addr[1:0] == 0 &&
        (o_tl_a_mask[3:2] == 0)) ||
       (o_tl_a_addr[1:0] == 2 &&
        (o_tl_a_mask[1:0] == 0)))) ||
     (o_tl_a_size == 2)) &&
    ((o_tl_a_opcode == 3'h0) ==
     ((o_tl_a_size == 0 &&
       ((o_tl_a_addr[1:0] == 0 && o_tl_a_mask == 4'b0001) ||
        (o_tl_a_addr[1:0] == 1 && o_tl_a_mask == 4'b0010) ||
        (o_tl_a_addr[1:0] == 2 && o_tl_a_mask == 4'b0100) ||
        (o_tl_a_addr[1:0] == 3 && o_tl_a_mask == 4'b1000))) ||
      (o_tl_a_size == 1 &&
       ((o_tl_a_addr[1:0] == 0 && o_tl_a_mask == 4'b0011) ||
        (o_tl_a_addr[1:0] == 2 && o_tl_a_mask == 4'b1100))) ||
      (o_tl_a_size == 2 && o_tl_a_mask == 4'b1111))));
as_tl_tag_direction: assert property (@(posedge i_clk_main)
    i_rst_n_main && o_tl_a_valid |->
    ((o_tl_a_opcode == 3'h4 &&
      o_tl_a_src[2] == 1'b0) ||
     ((o_tl_a_opcode == 3'h0 ||
       o_tl_a_opcode == 3'h1) &&
      o_tl_a_src[2] == 1'b1)));

// Reset contract is sampled synchronously at the Q3AFORMAL clock. Asynchronous
// assertion timing is not claimed by this one-clock proof profile.
as_reset_clears_valids: assert property (@(posedge i_clk_main)
    !i_rst_n_main |=>
    (!o_axi_rvalid &&
     !o_axi_bvalid &&
     !o_tl_a_valid &&
     !o_evt_orphan_resp &&
     !o_evt_bad_resp &&
     !o_evt_axi_err_rd &&
     !o_evt_axi_err_wr));
as_tl_d_ready_reset_low: assert property (@(posedge i_clk_main)
    !i_rst_n_main |=>
    !o_tl_d_ready);
as_tl_d_ready_second_cycle: assert property (@(posedge i_clk_main)
    !i_rst_n_main ##1
    i_rst_n_main |=>
    o_tl_d_ready);
as_tl_d_ready_sticky: assert property (@(posedge i_clk_main)
    i_rst_n_main && o_tl_d_ready |=>
    !i_rst_n_main ||
    o_tl_d_ready);

// Reachability goals are deliberately separate from proof claims.
c_axi_ar_accept: cover property (@(posedge i_clk_main)
    i_rst_n_main && i_axi_arvalid &&
    o_axi_arready);
c_axi_aw_accept: cover property (@(posedge i_clk_main)
    i_rst_n_main && i_axi_awvalid &&
    o_axi_awready);
c_axi_w_accept: cover property (@(posedge i_clk_main)
    i_rst_n_main && i_axi_wvalid &&
    o_axi_wready);
c_tl_a_get: cover property (@(posedge i_clk_main)
    i_rst_n_main && o_tl_a_valid &&
    o_tl_a_opcode == 3'h4 &&
    i_tl_a_ready);
c_tl_a_put: cover property (@(posedge i_clk_main)
    i_rst_n_main && o_tl_a_valid &&
    (o_tl_a_opcode == 3'h0 ||
     o_tl_a_opcode == 3'h1) &&
    i_tl_a_ready);
c_tl_a_stall: cover property (@(posedge i_clk_main)
    i_rst_n_main && o_tl_a_valid &&
    !i_tl_a_ready ##1
    o_tl_a_valid && i_tl_a_ready);
c_axi_r_stall: cover property (@(posedge i_clk_main)
    i_rst_n_main && o_axi_rvalid &&
    !i_axi_rready ##1
    o_axi_rvalid && i_axi_rready);
c_axi_b_stall: cover property (@(posedge i_clk_main)
    i_rst_n_main && o_axi_bvalid &&
    !i_axi_bready ##1
    o_axi_bvalid && i_axi_bready);
c_reset_release: cover property (@(posedge i_clk_main)
    !i_rst_n_main ##1
    i_rst_n_main ##1
    o_tl_d_ready);
endmodule
