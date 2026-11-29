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
// Scope: one positive-edge functional clock, CFG-FORMAL (32-bit data, 4 slots/direction,
// 2 AXI IDs), Q3AFORMAL free-event-mask development profile.
// Async reset assertion is modeled by the event profile; multi-clock and unbounded liveness remain out of scope.

// Environment assumptions: each AXI Manager holds VALID and payload through a
// stall; reset may abort an in-flight channel. Assumptions are independent per
// AXI channel and do not constrain the TL-UL device, so malformed D responses
// remain available for explicit fault checks in future checker properties.
`ifndef Q3A_D_READY_UNCONSTRAINED_AXI
as_axi_aw_stable: assume property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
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

as_axi_w_stable: assume property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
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

as_axi_ar_stable: assume property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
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

`endif

// AXI4 channel response stability: VALID and all response payload fields hold
// while READY is low, unless reset aborts the transfer (REQ-IF-001).
as_axi_r_stable: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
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

as_axi_b_stable: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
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
as_tl_a_valid_stable: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    i_rst_n_main &&
    o_tl_a_valid &&
    !i_tl_a_ready |=>
    !i_rst_n_main ||
    o_tl_a_valid);
as_tl_a_opcode_stable: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    i_rst_n_main && o_tl_a_valid &&
    !i_tl_a_ready |=>
    !i_rst_n_main ||
    o_tl_a_opcode == $past(o_tl_a_opcode));
as_tl_a_param_stable: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    i_rst_n_main && o_tl_a_valid &&
    !i_tl_a_ready |=>
    !i_rst_n_main ||
    o_tl_a_param == $past(o_tl_a_param));
as_tl_a_size_stable: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    i_rst_n_main && o_tl_a_valid &&
    !i_tl_a_ready |=>
    !i_rst_n_main ||
    o_tl_a_size == $past(o_tl_a_size));
as_tl_a_src_stable: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    i_rst_n_main && o_tl_a_valid &&
    !i_tl_a_ready |=>
    !i_rst_n_main ||
    o_tl_a_src == $past(o_tl_a_src));
as_tl_a_addr_stable: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    i_rst_n_main && o_tl_a_valid &&
    !i_tl_a_ready |=>
    !i_rst_n_main ||
    o_tl_a_addr == $past(o_tl_a_addr));
as_tl_a_mask_stable: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    i_rst_n_main && o_tl_a_valid &&
    !i_tl_a_ready |=>
    !i_rst_n_main ||
    o_tl_a_mask == $past(o_tl_a_mask));
as_tl_a_data_stable: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    i_rst_n_main && o_tl_a_valid &&
    !i_tl_a_ready |=>
    !i_rst_n_main ||
    o_tl_a_data == $past(o_tl_a_data));
as_tl_a_user_stable: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    i_rst_n_main && o_tl_a_valid &&
    !i_tl_a_ready |=>
    !i_rst_n_main ||
    o_tl_a_user == $past(o_tl_a_user));

// At the next clock sample, a stalled channel must still present the
// entire saved payload. Asynchronous reset cancels the hold obligation.
localparam int AXI_R_HOLD_W = PARA_AXI_ID_W + PARA_DATA_W + 3;
logic axi_r_hold_pending;
logic [AXI_R_HOLD_W-1:0] axi_r_held_payload, axi_r_payload;
logic axi_r_hold_ok;
assign axi_r_payload = {o_axi_rid, o_axi_rdata, o_axi_rresp, o_axi_rlast};
always_ff @(posedge i_clk_main or negedge i_rst_n_main) begin
    if (!i_rst_n_main) begin
        axi_r_hold_pending <= 1'b0;
        axi_r_held_payload <= '0;
    end else begin
        axi_r_hold_pending <= o_axi_rvalid && !i_axi_rready;
        if (o_axi_rvalid && !i_axi_rready) axi_r_held_payload <= axi_r_payload;
    end
end
assign axi_r_hold_ok = !axi_r_hold_pending ||
    (o_axi_rvalid && axi_r_payload == axi_r_held_payload);
as_axi_r_hold_reference: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    axi_r_hold_ok);

localparam int AXI_B_HOLD_W = PARA_AXI_ID_W + 2;
logic axi_b_hold_pending;
logic [AXI_B_HOLD_W-1:0] axi_b_held_payload, axi_b_payload;
logic axi_b_hold_ok;
assign axi_b_payload = {o_axi_bid, o_axi_bresp};
always_ff @(posedge i_clk_main or negedge i_rst_n_main) begin
    if (!i_rst_n_main) begin
        axi_b_hold_pending <= 1'b0;
        axi_b_held_payload <= '0;
    end else begin
        axi_b_hold_pending <= o_axi_bvalid && !i_axi_bready;
        if (o_axi_bvalid && !i_axi_bready) axi_b_held_payload <= axi_b_payload;
    end
end
assign axi_b_hold_ok = !axi_b_hold_pending ||
    (o_axi_bvalid && axi_b_payload == axi_b_held_payload);
as_axi_b_hold_reference: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    axi_b_hold_ok);

localparam int TL_A_HOLD_W = 6 + LPARA_SIZE_W + PARA_TL_SRC_W + PARA_ADDR_W +
            LPARA_STRB_W + PARA_DATA_W + PARA_TL_AUSER_W;
logic tl_a_hold_pending;
logic [TL_A_HOLD_W-1:0] tl_a_held_payload, tl_a_payload;
logic tl_a_hold_ok;
assign tl_a_payload = {o_tl_a_opcode, o_tl_a_param, o_tl_a_size, o_tl_a_src,
        o_tl_a_addr, o_tl_a_mask, o_tl_a_data, o_tl_a_user};
always_ff @(posedge i_clk_main or negedge i_rst_n_main) begin
    if (!i_rst_n_main) begin
        tl_a_hold_pending <= 1'b0;
        tl_a_held_payload <= '0;
    end else begin
        tl_a_hold_pending <= o_tl_a_valid && !i_tl_a_ready;
        if (o_tl_a_valid && !i_tl_a_ready) tl_a_held_payload <= tl_a_payload;
    end
end
assign tl_a_hold_ok = !tl_a_hold_pending ||
    (o_tl_a_valid && tl_a_payload == tl_a_held_payload);
as_tl_a_hold_reference: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    tl_a_hold_ok);

// Specification-grounded channel encodings and TL-UL request contract.
as_axi_response_encoding: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    i_rst_n_main &&
    ((!o_axi_rvalid ||
      o_axi_rresp[0] == 1'b0) &&
     (!o_axi_bvalid ||
      o_axi_bresp[0] == 1'b0)));
as_tl_a_opcode_param: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    i_rst_n_main && o_tl_a_valid |->
    ((o_tl_a_opcode == 3'h4 ||
      o_tl_a_opcode == 3'h0 ||
      o_tl_a_opcode == 3'h1) &&
     o_tl_a_param == 3'h0));
as_tl_get_blanked_data: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    i_rst_n_main && o_tl_a_valid &&
    o_tl_a_opcode == 3'h4 |->
    o_tl_a_data == 32'hFFFF_FFFF);
as_tl_user_encoding: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    i_rst_n_main && o_tl_a_valid |->
    ((o_tl_a_user[17:14] == 4'h6 ||
      o_tl_a_user[17:14] == 4'h9) &&
     o_tl_a_user[13:7] == 7'h7F &&
     o_tl_a_user[6:0] == 7'h7F));
as_tl_size_alignment: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    i_rst_n_main && o_tl_a_valid |->
    (o_tl_a_size <= 2 &&
     (o_tl_a_size != 1 ||
      o_tl_a_addr[0] == 1'b0) &&
     (o_tl_a_size != 2 ||
      o_tl_a_addr[1:0] == 2'b00)));
as_tl_get_mask: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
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
as_tl_put_mask_opcode: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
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
as_tl_tag_direction: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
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
// Beginning with the first released sample, READY is high at the next
// sample in the same reset epoch. An intervening reset cancels the attempt.
as_tl_d_ready_second_cycle: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    1'b1 |=> o_tl_d_ready);
as_tl_d_ready_sticky: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    i_rst_n_main && o_tl_d_ready |=>
    !i_rst_n_main ||
    o_tl_d_ready);

// The D channel accepts responses after the first clock with reset released.
// The reference does not observe AXI readiness, request traffic, or DUT state.
logic expected_d_ready;
always_ff @(posedge i_clk_main or negedge i_rst_n_main) begin
    if (!i_rst_n_main) expected_d_ready <= 1'b0;
    else expected_d_ready <= 1'b1;
end
logic d_ready_matches_schedule;
assign d_ready_matches_schedule = o_tl_d_ready == expected_d_ready;
as_tl_d_ready_matches_schedule: assert property (@(posedge i_clk_main)
    disable iff (!i_rst_n_main) d_ready_matches_schedule);

// Also check the first sample after a sampled reset, before that
// sample can set the readiness register.
as_tl_d_first_released_sample_not_ready: assert property (@(posedge i_clk_main)
    !i_rst_n_main ##1 i_rst_n_main |-> !o_tl_d_ready);
wire d_ready_closed_cover;
assign d_ready_closed_cover = (!i_axi_arvalid || o_axi_arready) &&
                              (!i_axi_awvalid || o_axi_awready) &&
                              (!i_axi_wvalid || o_axi_wready);
c_tl_d_ready_restart_between_samples: cover property (@(posedge i_clk_main)
    !i_rst_n_main ##1 (i_rst_n_main && !o_tl_d_ready)
    ##1 (i_rst_n_main && !o_tl_d_ready && d_ready_closed_cover)
    ##1 (i_rst_n_main && o_tl_d_ready && d_ready_closed_cover));

// Track the interval after reset before any AXI request or data is accepted.
logic axi_traffic_seen;
wire axi_ingress_handshake;
wire tl_d_handshake;

assign axi_ingress_handshake = (i_axi_arvalid && o_axi_arready) ||
                               (i_axi_awvalid && o_axi_awready) ||
                               (i_axi_wvalid && o_axi_wready);
assign tl_d_handshake = i_tl_d_valid && o_tl_d_ready;

always_ff @(posedge i_clk_main, negedge i_rst_n_main) begin
    if (!i_rst_n_main) axi_traffic_seen <= 1'b0;
    else if (axi_ingress_handshake) axi_traffic_seen <= 1'b1;
end

// With no accepted traffic since reset, no source tag can be allocated.
as_empty_epoch_orphan_event: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    !axi_traffic_seen && tl_d_handshake |=> o_evt_orphan_resp && !o_evt_bad_resp);
as_empty_epoch_no_spurious_orphan: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    !axi_traffic_seen && !tl_d_handshake |=> !o_evt_orphan_resp);
as_empty_epoch_orphan_no_completion: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    !axi_traffic_seen && tl_d_handshake && !axi_ingress_handshake |=>
    !o_axi_rvalid && !o_axi_bvalid);

c_empty_epoch_adjacent_orphans: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    (!axi_traffic_seen && !axi_ingress_handshake && tl_d_handshake)
    ##1 (!axi_traffic_seen && !axi_ingress_handshake && tl_d_handshake && o_evt_orphan_resp)
    ##1 (!tl_d_handshake && o_evt_orphan_resp)
    ##1 !o_evt_orphan_resp);

// The sample sequence qualifies the saved tag. The monitor pipeline survives
// DUT reset so it can compare a reply with a request from the preceding epoch.
logic [PARA_TL_SRC_W-1:0] stale_request_tag, stale_reset_tag, stale_release_tag;
logic stale_request_read, stale_reset_read, stale_release_read;
wire stale_request_sent, stale_release_sample, stale_d_handshake;
logic stale_epoch_live;

// A reset between sampled clock edges also clears the DUT event register.
always_ff @(posedge i_clk_main, negedge i_rst_n_main) begin
    if (!i_rst_n_main) stale_epoch_live <= 1'b0;
    else stale_epoch_live <= 1'b1;
end

assign stale_request_sent = i_rst_n_main && axi_traffic_seen &&
                            o_tl_a_valid && i_tl_a_ready && !tl_d_handshake;
assign stale_release_sample = i_rst_n_main && !axi_ingress_handshake && !tl_d_handshake;
assign stale_d_handshake = i_rst_n_main && stale_epoch_live && !axi_traffic_seen &&
                           !axi_ingress_handshake && tl_d_handshake &&
                           i_tl_d_src == stale_release_tag &&
                           i_tl_d_opcode == (stale_release_read ? 3'h1 : 3'h0);

always_ff @(posedge i_clk_main) begin
    stale_request_tag <= o_tl_a_src;
    stale_request_read <= o_tl_a_opcode == 3'h4;
    stale_reset_tag <= stale_request_tag;
    stale_reset_read <= stale_request_read;
    stale_release_tag <= stale_reset_tag;
    stale_release_read <= stale_reset_read;
end

as_stale_d_after_reset: assert property (@(posedge i_clk_main)
    stale_request_sent ##1 !i_rst_n_main ##1 stale_release_sample ##1 stale_d_handshake
    |=> !i_rst_n_main || !stale_epoch_live ||
    (o_evt_orphan_resp && !o_evt_bad_resp && !o_axi_rvalid && !o_axi_bvalid));

c_stale_read_after_reset: cover property (@(posedge i_clk_main)
    stale_request_sent ##1 !i_rst_n_main ##1 stale_release_sample
    ##1 (stale_d_handshake && stale_release_read)
    ##1 (i_rst_n_main && o_evt_orphan_resp && !o_evt_bad_resp && !o_axi_rvalid && !o_axi_bvalid));
c_stale_write_after_reset: cover property (@(posedge i_clk_main)
    stale_request_sent ##1 !i_rst_n_main ##1 stale_release_sample
    ##1 (stale_d_handshake && !stale_release_read)
    ##1 (i_rst_n_main && o_evt_orphan_resp && !o_evt_bad_resp && !o_axi_rvalid && !o_axi_bvalid));

// Fault injection for one full-width, single-beat read in an empty epoch.
// The tag is learned from the accepted TileLink request, independently of
// the bridge's slot-table implementation.
localparam logic [2:0] ORPHAN_IDLE = 3'd0, ORPHAN_WAIT_A = 3'd1,
                       ORPHAN_WAIT_D = 3'd2, ORPHAN_WAIT_R = 3'd3,
                       ORPHAN_DONE = 3'd4;
logic [2:0] orphan_read_phase;
logic [PARA_AXI_ID_W-1:0] orphan_read_id;
logic [PARA_TL_SRC_W-1:0] orphan_read_tag;
logic [PARA_DATA_W-1:0] orphan_read_data;
logic orphan_wrong_tag_seen;
wire orphan_single_ar, orphan_tl_a_accept, orphan_wrong_tag_d;

assign orphan_single_ar = i_axi_arvalid && o_axi_arready &&
                          !(i_axi_awvalid && o_axi_awready) &&
                          !(i_axi_wvalid && o_axi_wready) &&
                          i_axi_arlen == 0 && i_axi_arsize == $clog2(PARA_DATA_W / 8) &&
                          i_axi_arburst == 2'b01 &&
                          (i_axi_araddr & ((PARA_DATA_W / 8) - 1)) == 0;
assign orphan_tl_a_accept = o_tl_a_valid && i_tl_a_ready;
assign orphan_wrong_tag_d = orphan_read_phase == ORPHAN_WAIT_D &&
                            !axi_ingress_handshake && tl_d_handshake &&
                            i_tl_d_src != orphan_read_tag;

always_ff @(posedge i_clk_main, negedge i_rst_n_main) begin
    if (!i_rst_n_main) begin
        orphan_read_phase <= ORPHAN_IDLE;
        orphan_read_id <= '0;
        orphan_read_tag <= '0;
        orphan_read_data <= '0;
        orphan_wrong_tag_seen <= 1'b0;
    end else begin
        case (orphan_read_phase)
            ORPHAN_IDLE: if (axi_ingress_handshake || tl_d_handshake) begin
                if (orphan_single_ar && !tl_d_handshake &&
                    !orphan_tl_a_accept && !axi_traffic_seen) begin
                    orphan_read_phase <= ORPHAN_WAIT_A;
                    orphan_read_id <= i_axi_arid;
                end else orphan_read_phase <= ORPHAN_DONE;
            end
            ORPHAN_WAIT_A: if (axi_ingress_handshake || tl_d_handshake) begin
                orphan_read_phase <= ORPHAN_DONE;
            end else if (orphan_tl_a_accept) begin
                if (o_tl_a_opcode == 3'h4) begin
                    orphan_read_phase <= ORPHAN_WAIT_D;
                    orphan_read_tag <= o_tl_a_src;
                end else orphan_read_phase <= ORPHAN_DONE;
            end
            ORPHAN_WAIT_D: if (axi_ingress_handshake) begin
                orphan_read_phase <= ORPHAN_DONE;
            end else if (tl_d_handshake) begin
                if (orphan_wrong_tag_d) begin
                    orphan_wrong_tag_seen <= 1'b1;
                end else if (orphan_wrong_tag_seen && !i_tl_d_err && i_tl_d_opcode == 3'h1) begin
                    orphan_read_phase <= ORPHAN_WAIT_R;
                    orphan_read_data <= i_tl_d_data;
                end else orphan_read_phase <= ORPHAN_DONE;
            end
            ORPHAN_WAIT_R: if (axi_ingress_handshake || tl_d_handshake ||
                              (o_axi_rvalid && i_axi_rready)) begin
                orphan_read_phase <= ORPHAN_DONE;
            end
            default: orphan_read_phase <= ORPHAN_DONE;
        endcase
    end
end

as_orphan_with_live_read_event: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    orphan_wrong_tag_d |=> o_evt_orphan_resp && !o_evt_bad_resp);
as_orphan_with_live_read_no_early_completion: assert property (@(posedge i_clk_main)
    i_rst_n_main && orphan_read_phase == ORPHAN_WAIT_D |-> !o_axi_rvalid && !o_axi_bvalid);
as_orphan_with_live_read_matching_data: assert property (@(posedge i_clk_main)
    i_rst_n_main && orphan_read_phase == ORPHAN_WAIT_R && o_axi_rvalid |->
    o_axi_rid == orphan_read_id && o_axi_rdata == orphan_read_data &&
    o_axi_rresp == 2'b00 && o_axi_rlast);

c_orphan_with_live_read_event: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    orphan_wrong_tag_d ##1 (o_evt_orphan_resp && !o_evt_bad_resp));
c_orphan_with_live_read_recovery: cover property (@(posedge i_clk_main)
    i_rst_n_main && orphan_read_phase == ORPHAN_WAIT_R && o_axi_rvalid && i_axi_rready &&
    o_axi_rid == orphan_read_id && o_axi_rdata == orphan_read_data &&
    o_axi_rresp == 2'b00 && o_axi_rlast);

// This isolated legal-device environment is selected by the tag manifest.
`ifdef Q3A_TAG_LEGAL_ENV
localparam int TAG_COUNT = PARA_NUM_RD + PARA_NUM_WR;
localparam int TAG_SLOT_WIDTH = $clog2(PARA_NUM_RD > PARA_NUM_WR ? PARA_NUM_RD : PARA_NUM_WR);
logic [TAG_COUNT-1:0] tag_live, tag_retired;
wire [TAG_COUNT-1:0] tag_a_select, tag_d_select, tag_d_opcode_ok;
wire tag_a_fire, tag_d_fire;

assign tag_a_fire = o_tl_a_valid && i_tl_a_ready;
assign tag_d_fire = i_tl_d_valid && o_tl_d_ready;

for (genvar slot = 0; slot < TAG_COUNT; slot = slot + 1) begin : g_tag_monitor
    localparam logic TAG_WRITE = slot >= PARA_NUM_RD;
    localparam int TAG_INDEX = TAG_WRITE ? slot - PARA_NUM_RD : slot;
    localparam logic [PARA_TL_SRC_W-1:0] TAG_CODE =
        PARA_TL_SRC_W'(TAG_INDEX | (TAG_WRITE ? (32'd1 << TAG_SLOT_WIDTH) : 32'd0));

    assign tag_a_select[slot] = o_tl_a_src == TAG_CODE;
    assign tag_d_select[slot] = i_tl_d_src == TAG_CODE;
    assign tag_d_opcode_ok[slot] = i_tl_d_opcode == (TAG_WRITE ? 3'h0 : 3'h1);

    always_ff @(posedge i_clk_main, negedge i_rst_n_main) begin
        if (!i_rst_n_main) begin
            tag_live[slot] <= 1'b0;
            tag_retired[slot] <= 1'b0;
        end else begin
            // If a D handshake and A handshake coincide on a live tag,
            // the former completes the old request and the latter opens a new one.
            if (tag_a_fire && tag_a_select[slot]) tag_live[slot] <= 1'b1;
            else if (tag_d_fire && tag_d_select[slot]) tag_live[slot] <= 1'b0;
            if (tag_d_fire && tag_d_select[slot] && tag_live[slot]) tag_retired[slot] <= 1'b1;
        end
    end
end

wire tag_d_wrong_opcode;
assign tag_d_wrong_opcode = tag_d_fire && !(|(tag_d_select & tag_d_opcode_ok));
`ifdef Q3A_D_BAD_OPCODE_ENV
// Fault injection permits one mismatched opcode per reset epoch on a live tag.
logic bad_opcode_injected;
logic [PARA_TL_SRC_W-1:0] bad_opcode_tag;
always_ff @(posedge i_clk_main, negedge i_rst_n_main) begin
    if (!i_rst_n_main) begin
        bad_opcode_injected <= 1'b0;
        bad_opcode_tag <= '0;
    end else if (tag_d_wrong_opcode) begin
        bad_opcode_injected <= 1'b1;
        bad_opcode_tag <= i_tl_d_src;
    end
end
am_tag_bad_opcode_device: assume property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    i_tl_d_valid |-> (|(tag_d_select & tag_live)) &&
    (!bad_opcode_injected || (|(tag_d_select & tag_d_opcode_ok))));
as_d_bad_opcode_event: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    tag_d_wrong_opcode |=> o_evt_bad_resp && !o_evt_orphan_resp);
as_d_bad_opcode_event_clears: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    !tag_d_wrong_opcode |=> !o_evt_bad_resp);
`elsif Q3A_TAG_LIVE_ONLY_ENV
// Error-injection model: D must address an issued tag; every opcode is allowed.
am_tag_live_device: assume property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    i_tl_d_valid |-> |(tag_d_select & tag_live));
`else
am_tag_legal_device: assume property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    i_tl_d_valid |-> |(tag_d_select & tag_live & tag_d_opcode_ok));
`endif

as_tag_a_encoding: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    tag_a_fire |->
    ((o_tl_a_opcode == 3'h4 && |tag_a_select[PARA_NUM_RD-1:0]) ||
     ((o_tl_a_opcode == 3'h0 || o_tl_a_opcode == 3'h1) &&
      |tag_a_select[TAG_COUNT-1:PARA_NUM_RD])));
as_tag_unique_outstanding: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    tag_a_fire |-> !(|(tag_a_select & tag_live &
                        ~(tag_d_select & {TAG_COUNT{tag_d_fire}}))));
as_tag_legal_response_not_orphan: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    tag_d_fire && !tag_d_wrong_opcode |=> !o_evt_orphan_resp && !o_evt_bad_resp);

// Finish the witness at a sample that opens no AXI hold obligation.
wire tag_cover_closed;
assign tag_cover_closed = (!i_axi_arvalid || o_axi_arready) &&
                          (!i_axi_awvalid || o_axi_awready) &&
                          (!i_axi_wvalid || o_axi_wready);

wire cap_read_full, cap_write_full, cap_read_a, cap_write_a;
wire cap_read_d, cap_write_d;
wire cap_read_waiter, cap_write_waiter;
logic cap_read_waiting, cap_write_waiting;
logic cap_read_released, cap_write_released;
logic [PARA_TL_SRC_W-1:0] cap_read_released_tag, cap_write_released_tag;

assign cap_read_full = &tag_live[PARA_NUM_RD-1:0];
assign cap_write_full = &tag_live[TAG_COUNT-1:PARA_NUM_RD];
assign cap_read_a = tag_a_fire && o_tl_a_opcode == 3'h4;
assign cap_write_a = tag_a_fire && (o_tl_a_opcode == 3'h0 || o_tl_a_opcode == 3'h1);
assign cap_read_d = tag_d_fire && (|tag_d_select[PARA_NUM_RD-1:0]);
assign cap_write_d = tag_d_fire && (|tag_d_select[TAG_COUNT-1:PARA_NUM_RD]);

assign cap_read_waiter = cap_read_full && !cap_read_d && !cap_read_a &&
                         i_axi_arvalid && o_axi_arready && i_axi_arlen == 0 &&
                         i_axi_arburst == 2'b01 && i_axi_arsize == $clog2(PARA_DATA_W / 8) &&
                         (i_axi_araddr & ((PARA_DATA_W / 8) - 1)) == 0;
assign cap_write_waiter = cap_write_full && !cap_write_d && !cap_write_a &&
                          i_axi_awvalid && o_axi_awready && i_axi_awlen == 0 &&
                         i_axi_awburst == 2'b01 && i_axi_awsize == $clog2(PARA_DATA_W / 8) &&
                         (i_axi_awaddr & ((PARA_DATA_W / 8) - 1)) == 0;

// Tie tag reuse to a run that accepted an additional address while full.
always_ff @(posedge i_clk_main, negedge i_rst_n_main) begin
    if (!i_rst_n_main) begin
        cap_read_waiting <= 1'b0;
        cap_write_waiting <= 1'b0;
        cap_read_released <= 1'b0;
        cap_write_released <= 1'b0;
        cap_read_released_tag <= '0;
        cap_write_released_tag <= '0;
    end else begin
        if (cap_read_waiter) cap_read_waiting <= 1'b1;
        else if (cap_read_d) cap_read_waiting <= 1'b0;
        if (cap_read_waiting && cap_read_full && cap_read_d) begin
            cap_read_released <= 1'b1;
            cap_read_released_tag <= i_tl_d_src;
        end else if (cap_read_a && o_tl_a_src == cap_read_released_tag) begin
            cap_read_released <= 1'b0;
        end
        if (cap_write_waiter) cap_write_waiting <= 1'b1;
        else if (cap_write_d) cap_write_waiting <= 1'b0;
        if (cap_write_waiting && cap_write_full && cap_write_d) begin
            cap_write_released <= 1'b1;
            cap_write_released_tag <= i_tl_d_src;
        end else if (cap_write_a && o_tl_a_src == cap_write_released_tag) begin
            cap_write_released <= 1'b0;
        end
    end
end

as_cap_read_blocks_without_completion: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    cap_read_full && !cap_read_d |-> !cap_read_a);
as_cap_write_blocks_without_completion: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    cap_write_full && !cap_write_d |-> !cap_write_a);

// Require an AXI address handshake while full and no completion on that edge.
c_cap_read_full_with_waiter: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    tag_cover_closed && cap_read_waiter);
c_cap_write_full_with_waiter: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    tag_cover_closed && cap_write_waiter);
c_cap_read_reuse_after_full: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    tag_cover_closed && cap_read_released && cap_read_a && o_tl_a_src == cap_read_released_tag);
c_cap_write_reuse_after_full: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    tag_cover_closed && cap_write_released && cap_write_a && o_tl_a_src == cap_write_released_tag);

c_tag_concurrent_read_write: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    tag_cover_closed && (|tag_live[PARA_NUM_RD-1:0]) && (|tag_live[TAG_COUNT-1:PARA_NUM_RD]));
c_tag_reuse_after_response: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    tag_cover_closed && tag_a_fire && (|(tag_a_select & tag_retired & ~tag_live)));
`ifdef Q3A_D_BAD_OPCODE_ENV
c_bad_read_tag_reused: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    tag_cover_closed && bad_opcode_injected && tag_a_fire && o_tl_a_opcode == 3'h4 &&
    o_tl_a_src == bad_opcode_tag && (|(tag_a_select & tag_retired & ~tag_live)));
c_bad_write_tag_reused: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    tag_cover_closed && bad_opcode_injected && tag_a_fire &&
    (o_tl_a_opcode == 3'h0 || o_tl_a_opcode == 3'h1) &&
    o_tl_a_src == bad_opcode_tag && (|(tag_a_select & tag_retired & ~tag_live)));
`endif
`ifdef Q3A_WRITE_BURST_ENV
// Track the first isolated, aligned, full-width burst of up to four beats.
// Independent AW and W counters also recognize W-before-AW arrivals.
localparam int WRITE_BURST_BYTES = PARA_DATA_W / 8;
localparam int WRITE_BURST_SIZE = $clog2(WRITE_BURST_BYTES);
logic wb_aw_seen, wb_stop, wb_b_seen, wb_w_before_aw, wb_aw_lock;
logic [2:0] wb_expected, wb_w_count, wb_a_count, wb_d_count;
logic [PARA_ADDR_W-1:0] wb_next_addr;
`ifdef Q3A_WRITE_GEOMETRY_ENV
logic [PARA_ADDR_W-1:0] wg_first_addr, wg_wrap_mask;
logic [2:0] wg_size;
logic [1:0] wg_kind;
logic wg_wrap_seen, wg_clip_seen;
wire [31:0] wg_aw_bytes, wg_aw_span, wg_aw_page, wg_aligned_lane, wg_lo_lane, wg_hi_lane;
wire [PARA_ADDR_W-1:0] wg_bytes, wg_aligned, wg_linear_next, wg_wrapped_next;
wire [LPARA_STRB_W-1:0] wg_lane_mask, wg_region;
wire [3:0] wg_trimmed_beat;
assign wg_aw_bytes = 32'd1 << i_axi_awsize;
assign wg_aw_span = {29'd0, wb_aw_length} << i_axi_awsize;
assign wg_aw_page = {20'd0, i_axi_awaddr[11:0]} & ~(wg_aw_bytes - 32'd1);
assign wg_bytes = PARA_ADDR_W'(1) << wg_size;
assign wg_aligned = wb_next_addr & ~(wg_bytes - PARA_ADDR_W'(1));
assign wg_linear_next = wg_aligned + wg_bytes;
assign wg_wrapped_next = (wg_aligned & ~wg_wrap_mask) | (wg_linear_next & wg_wrap_mask);
assign wg_aligned_lane = 32'(wg_aligned & PARA_ADDR_W'(WRITE_BURST_BYTES - 1));
assign wg_lo_lane = 32'(wb_next_addr & PARA_ADDR_W'(WRITE_BURST_BYTES - 1));
assign wg_hi_lane = wg_aligned_lane + 32'(wg_bytes);
for (genvar lane = 0; lane < LPARA_STRB_W; lane = lane + 1) begin : g_write_lane
    assign wg_lane_mask[lane] = lane >= wg_lo_lane && lane < wg_hi_lane;
    assign wg_region[lane] = lane >= wg_aligned_lane && lane < wg_hi_lane;
end
`endif
logic [PARA_AXI_ID_W-1:0] wb_id;
wire wb_aw, wb_w, wb_a, wb_d, wb_b, wb_clean_aw;
wire [3:0] wb_payload_match, wb_wlast, wb_captured;
wire [2:0] wb_aw_length;
logic wb_zero_mask_seen, wb_sparse_mask_seen, wb_full_mask_seen;
always_ff @(posedge i_clk_main, negedge i_rst_n_main) begin
    if (!i_rst_n_main) begin
        wb_zero_mask_seen <= 1'b0;
        wb_sparse_mask_seen <= 1'b0;
        wb_full_mask_seen <= 1'b0;
    end else if (!wb_stop && wb_w) begin
        if (i_axi_wstrb == '0) wb_zero_mask_seen <= 1'b1;
        if (i_axi_wstrb == LPARA_STRB_W'(4'b0101)) wb_sparse_mask_seen <= 1'b1;
        if (&i_axi_wstrb) wb_full_mask_seen <= 1'b1;
    end
end


assign wb_aw = i_axi_awvalid && o_axi_awready;
assign wb_w = i_axi_wvalid && o_axi_wready;
assign wb_a = tag_a_fire;
assign wb_d = tag_d_fire;
assign wb_b = o_axi_bvalid && i_axi_bready;
assign wb_aw_length = {1'b0, i_axi_awlen[1:0]} + 3'd1;
`ifdef Q3A_WRITE_GEOMETRY_ENV
assign wb_clean_aw = i_axi_awlen < 4 && i_axi_awsize <= WRITE_BURST_SIZE &&
    ((i_axi_awburst == 2'b00) ||
     (i_axi_awburst == 2'b01 && wg_aw_page + wg_aw_span <= 4096) ||
     (i_axi_awburst == 2'b10 && (wb_aw_length == 2 || wb_aw_length == 4) &&
      (i_axi_awaddr & PARA_ADDR_W'(wg_aw_bytes - 1)) == 0));
`else
assign wb_clean_aw = i_axi_awlen < 4 && i_axi_awburst == 2'b01 &&
    i_axi_awsize == WRITE_BURST_SIZE &&
    (i_axi_awaddr & (WRITE_BURST_BYTES - 1)) == 0 &&
    (32'(i_axi_awaddr[11:0]) + ((32'(i_axi_awlen) + 32'd1) << WRITE_BURST_SIZE)) <= 32'd4096;

`endif
for (genvar beat = 0; beat < 4; beat = beat + 1) begin : g_write_payload
    logic [PARA_DATA_W-1:0] data_q;
    logic [LPARA_STRB_W-1:0] mask_q;
    always_ff @(posedge i_clk_main, negedge i_rst_n_main) begin
        if (!i_rst_n_main) begin
            data_q <= '0;
            mask_q <= '0;
            wb_wlast[beat] <= 1'b0;
            wb_captured[beat] <= 1'b0;
        end else if (!wb_stop && wb_w && wb_w_count == beat) begin
            data_q <= i_axi_wdata;
            mask_q <= i_axi_wstrb;
            wb_wlast[beat] <= i_axi_wlast;
            wb_captured[beat] <= 1'b1;
        end
    end
`ifdef Q3A_WRITE_GEOMETRY_ENV
    logic [LPARA_STRB_W-1:0] expected_mask;
    assign expected_mask = mask_q & wg_lane_mask;
    assign wb_payload_match[beat] = wb_a_count == beat && wb_captured[beat] &&
        o_tl_a_data == data_q && o_tl_a_mask == expected_mask &&
        o_tl_a_opcode == ((expected_mask == wg_region) ? 3'h0 : 3'h1);
    assign wg_trimmed_beat[beat] = wb_a_count == beat && wb_captured[beat] && expected_mask != mask_q;
`else
    assign wb_payload_match[beat] = wb_a_count == beat && wb_captured[beat] &&
        o_tl_a_data == data_q && o_tl_a_mask == mask_q &&
        o_tl_a_opcode == ((&mask_q) ? 3'h0 : 3'h1);
`endif
end

always_ff @(posedge i_clk_main, negedge i_rst_n_main) begin
    if (!i_rst_n_main) begin
        wb_aw_seen <= 1'b0;
        wb_aw_lock <= 1'b0;
        wb_stop <= 1'b0;
        wb_b_seen <= 1'b0;
        wb_w_before_aw <= 1'b0;
        wb_expected <= '0;
        wb_w_count <= '0;
        wb_a_count <= '0;
        wb_d_count <= '0;
        wb_next_addr <= '0;
`ifdef Q3A_WRITE_GEOMETRY_ENV
        wg_first_addr <= '0;
        wg_wrap_mask <= '0;
        wg_size <= '0;
        wg_kind <= '0;
        wg_wrap_seen <= 1'b0;
        wg_clip_seen <= 1'b0;
`endif
        wb_id <= '0;
    end else if (!wb_stop) begin
        if (i_axi_arvalid && o_axi_arready) wb_stop <= 1'b1;
        if (wb_aw) begin
            if (wb_aw_seen || !wb_clean_aw || wb_w_count > wb_aw_length ||
                (wb_w_count == wb_aw_length && wb_w))
                wb_stop <= 1'b1;
            else begin
                wb_aw_seen <= 1'b1;
                wb_aw_lock <= i_axi_awlock;
                wb_expected <= wb_aw_length;
                wb_next_addr <= i_axi_awaddr;
`ifdef Q3A_WRITE_GEOMETRY_ENV
                wg_first_addr <= i_axi_awaddr;
                wg_wrap_mask <= PARA_ADDR_W'(wg_aw_span - 1);
                wg_size <= i_axi_awsize;
                wg_kind <= i_axi_awburst;
`endif
                wb_id <= i_axi_awid;
            end
        end
        if (wb_w) begin
            if (wb_w_count == 4 || (wb_aw_seen && wb_w_count >= wb_expected))
                wb_stop <= 1'b1;
            else begin
                wb_w_count <= wb_w_count + 3'd1;
                if (!wb_aw_seen && !wb_aw) wb_w_before_aw <= 1'b1;
            end
        end
        if (wb_a) begin
            wb_a_count <= wb_a_count + 3'd1;
`ifdef Q3A_WRITE_GEOMETRY_ENV
            if (wb_aw_seen) begin
                case (wg_kind)
                    2'b01: wb_next_addr <= wg_linear_next;
                    2'b10: begin
                        wb_next_addr <= wg_wrapped_next;
                        if (wb_next_addr < wg_first_addr) wg_wrap_seen <= 1'b1;
                    end
                    default: ;
                endcase
                if (|wg_trimmed_beat) wg_clip_seen <= 1'b1;
            end
`else
            if (wb_aw_seen) wb_next_addr <= wb_next_addr + PARA_ADDR_W'(WRITE_BURST_BYTES);
`endif
        end
        if (wb_d) wb_d_count <= wb_d_count + 3'd1;
        if (wb_b) wb_b_seen <= 1'b1;
    end
end

`ifdef Q3A_WRITE_GEOMETRY_ENV
as_write_burst_geometry: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    !wb_stop && wb_a |->
    wb_aw_seen && wb_a_count < wb_expected && wb_a_count < wb_w_count &&
    o_tl_a_addr == wg_aligned && o_tl_a_size == wg_size && (|wb_payload_match));
wire wg_done;
assign wg_done = tag_cover_closed && !wb_stop && wb_aw_seen && wb_expected == 4 &&
    wb_w_count == 4 && wb_a_count == 4 && wb_d_count == 4 && wb_b_seen &&
    wb_wlast == 4'b1000 && wg_clip_seen;
c_write_fixed_unaligned: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    wg_done && wg_kind == 2'b00 && wg_size == 1 && wg_first_addr[0]);
c_write_incr_unaligned: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    wg_done && wg_kind == 2'b01 && wg_size == 1 && wg_first_addr[0]);
c_write_wrap_four: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    wg_done && wg_kind == 2'b10 && wg_size == 1 && wg_wrap_seen);
`else
as_write_burst_put_payload: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    !wb_stop && wb_a |->
    wb_aw_seen && wb_a_count < wb_expected && wb_a_count < wb_w_count &&
    o_tl_a_addr == wb_next_addr && o_tl_a_size == WRITE_BURST_SIZE && (|wb_payload_match));
`endif
as_write_burst_b_after_responses: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    !wb_stop && o_axi_bvalid |-> wb_aw_seen && !wb_b_seen &&
    wb_w_count == wb_expected && wb_a_count == wb_expected && wb_d_count == wb_expected &&
    o_axi_bid == wb_id);

c_write_burst_four_beats: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    tag_cover_closed && !wb_stop && wb_aw_seen && wb_expected == 4 &&
    wb_w_count == 4 && wb_a_count == 4 && wb_d_count == 4 && wb_b_seen && wb_wlast == 4'b1000);
c_write_burst_w_before_aw: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    tag_cover_closed && !wb_stop && wb_aw_seen && wb_w_before_aw && wb_expected == 4 &&
    wb_w_count == 4 && wb_a_count == 4 && wb_d_count == 4 && wb_b_seen && wb_wlast == 4'b1000);
c_write_burst_diverse_strobes: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    tag_cover_closed && !wb_stop && wb_aw_seen && wb_expected == 4 &&
    wb_w_count == 4 && wb_a_count == 4 && wb_d_count == 4 && wb_b_seen && wb_wlast == 4'b1000 &&
    wb_zero_mask_seen && wb_sparse_mask_seen && wb_full_mask_seen);
// Compare consumed burst metadata with the accumulated external event pulses.
// The event may precede the external A handshake when the A register stalls.
wire [3:0] wb_last_mismatch;
wire [2:0] wb_last_mismatch_count;
logic [2:0] wb_error_events;
logic wb_error_overflow;

for (genvar beat = 0; beat < 4; beat = beat + 1) begin : g_write_last
    assign wb_last_mismatch[beat] = wb_captured[beat] && beat < wb_expected &&
                                   (wb_wlast[beat] != (beat + 1 == wb_expected));
end
assign wb_last_mismatch_count = {2'b00, wb_last_mismatch[0]} + {2'b00, wb_last_mismatch[1]} +
                                {2'b00, wb_last_mismatch[2]} + {2'b00, wb_last_mismatch[3]};

always_ff @(posedge i_clk_main, negedge i_rst_n_main) begin
    if (!i_rst_n_main) begin
        wb_error_events <= '0;
        wb_error_overflow <= 1'b0;
    end else if (!wb_stop && o_evt_axi_err_wr) begin
        if (wb_error_events == 4) wb_error_overflow <= 1'b1;
        else wb_error_events <= wb_error_events + 3'd1;
    end
end

as_write_last_error_count_at_b: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    !wb_stop && wb_aw_seen && o_axi_bvalid |->
    !wb_error_overflow &&
    wb_error_events + {2'b00, o_evt_axi_err_wr} == wb_last_mismatch_count);

wire wb_last_four_completed;
assign wb_last_four_completed = !wb_stop && wb_aw_seen && wb_expected == 4 &&
    wb_w_count == 4 && wb_a_count == 4 && wb_d_count == 4 && wb_b_seen &&
    wb_error_events == 1 && !wb_error_overflow && !o_evt_axi_err_wr;
c_write_last_early: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    tag_cover_closed && wb_last_four_completed && wb_wlast == 4'b1001);
c_write_last_missing: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    tag_cover_closed && wb_last_four_completed && wb_wlast == 4'b0000);

// A write error is sticky until the burst B response.
logic wb_any_d_error;
always_ff @(posedge i_clk_main, negedge i_rst_n_main) begin
    if (!i_rst_n_main) wb_any_d_error <= 1'b0;
    else if (!wb_stop && wb_d && (i_tl_d_err || tag_d_wrong_opcode)) wb_any_d_error <= 1'b1;
end

as_write_d_error_sticky: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    !wb_stop && wb_aw_seen && o_axi_bvalid && wb_any_d_error |-> o_axi_bresp == 2'b10);
c_write_exclusive_normal_okay: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    !wb_stop && tag_cover_closed && wb_aw_seen && wb_aw_lock && wb_expected == 1 && !wb_b_seen &&
    wb_w_count == 1 && wb_a_count == 1 && wb_d_count == 1 && wb_wlast[0] &&
    !wb_any_d_error && wb_b && o_axi_bid == wb_id && o_axi_bresp == 2'b00);
c_write_d_error_then_clean: cover property (@(posedge i_clk_main)
    (i_rst_n_main && !wb_stop && wb_aw_seen && wb_expected == 4 &&
     wb_d && i_tl_d_err && wb_d_count == 0)
    ##1 (i_rst_n_main && !wb_stop && wb_d && !i_tl_d_err && wb_d_count == 1)
    ##1 (i_rst_n_main && !wb_stop && wb_d && !i_tl_d_err && wb_d_count == 2)
    ##1 (i_rst_n_main && !wb_stop && wb_d && !i_tl_d_err && wb_d_count == 3)
    ##1 (i_rst_n_main && !wb_stop && tag_cover_closed && wb_b && o_axi_bresp == 2'b10 &&
         wb_w_count == 4 && wb_a_count == 4 && wb_wlast == 4'b1000));
`ifdef Q3A_D_BAD_OPCODE_ENV
c_write_wrong_d_opcode: cover property (@(posedge i_clk_main)
    (i_rst_n_main && !wb_stop && wb_aw_seen && wb_expected == 1 && wb_wlast[0] &&
     wb_d && tag_d_wrong_opcode && i_tl_d_opcode == 3'h1 && !i_tl_d_err)
    ##1 (i_rst_n_main && !wb_stop && tag_cover_closed && wb_b && o_axi_bresp == 2'b10 &&
         wb_w_count == 1 && wb_a_count == 1 && wb_d_count == 1 &&
         o_evt_bad_resp && !o_evt_orphan_resp));
`endif
`endif

`ifdef Q3A_ILLEGAL_WRITE_ENV
// Classify one AW and track W independently so data may arrive before AW.
wire [31:0] iw_bytes, iw_mask, iw_aligned_page, iw_beats, iw_end;
wire [5:0] iw_causes;
wire iw_aw, iw_w, iw_b, iw_last_correct;
logic [5:0] iw_kind;
logic iw_active, iw_excluded, iw_a_seen, iw_b_seen, iw_last_extra, iw_event_extra;
logic [1:0] iw_events;
logic [8:0] iw_expected, iw_count, iw_last_pos;
logic [PARA_AXI_ID_W-1:0] iw_id;

assign iw_bytes = 32'd1 << i_axi_awsize;
assign iw_mask = iw_bytes - 32'd1;
assign iw_aligned_page = {20'd0, i_axi_awaddr[11:0]} & ~iw_mask;
assign iw_beats = {24'd0, i_axi_awlen} + 32'd1;
assign iw_end = iw_aligned_page + (iw_beats << i_axi_awsize);
assign iw_causes[0] = i_axi_awburst == 2'b11;
assign iw_causes[1] = iw_bytes > PARA_DATA_W / 8;
assign iw_causes[2] = i_axi_awburst == 2'b10 &&
    !(iw_beats == 2 || iw_beats == 4 || iw_beats == 8 || iw_beats == 16);
assign iw_causes[3] = i_axi_awburst == 2'b10 && (({20'd0, i_axi_awaddr[11:0]} & iw_mask) != 0);
assign iw_causes[4] = i_axi_awburst == 2'b00 && iw_beats > 16;
assign iw_causes[5] = i_axi_awburst == 2'b01 && iw_end > 4096;
assign iw_aw = i_axi_awvalid && o_axi_awready;
assign iw_w = i_axi_wvalid && o_axi_wready;
assign iw_b = o_axi_bvalid && i_axi_bready;
assign iw_last_correct = iw_last_pos == iw_expected && !iw_last_extra;

always_ff @(posedge i_clk_main, negedge i_rst_n_main) begin
    if (!i_rst_n_main) begin
        iw_active <= 1'b0;
        iw_excluded <= 1'b0;
        iw_a_seen <= 1'b0;
        iw_b_seen <= 1'b0;
        iw_last_extra <= 1'b0;
        iw_event_extra <= 1'b0;
        iw_events <= '0;
        iw_kind <= '0;
        iw_expected <= '0;
        iw_count <= '0;
        iw_last_pos <= '0;
        iw_id <= '0;
    end else if (!iw_excluded) begin
        if (i_axi_arvalid && o_axi_arready) iw_excluded <= 1'b1;
        if (iw_aw) begin
            if (!iw_active && (|iw_causes) && {23'd0, iw_count} <= iw_beats &&
                !(iw_w && {23'd0, iw_count} == iw_beats)) begin
                iw_active <= 1'b1;
                iw_expected <= {1'b0, i_axi_awlen} + 9'd1;
                iw_kind <= iw_causes;
                iw_id <= i_axi_awid;
            end else iw_excluded <= 1'b1;
        end
        if (iw_w) begin
            if (iw_count == 9'd256 || (iw_active && iw_count >= iw_expected))
                iw_excluded <= 1'b1;
            else begin
                iw_count <= iw_count + 9'd1;
                if (i_axi_wlast) begin
                    if (iw_last_pos != 0) iw_last_extra <= 1'b1;
                    else iw_last_pos <= iw_count + 9'd1;
                end
            end
        end
        if (o_tl_a_valid) iw_a_seen <= 1'b1;
        if (iw_b) iw_b_seen <= 1'b1;
        if (o_evt_axi_err_wr) begin
            if (iw_events == 2) iw_event_extra <= 1'b1;
            else iw_events <= iw_events + 2'd1;
        end
    end
end

as_illegal_write_no_tl_request: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    iw_active && !iw_excluded |-> !o_tl_a_valid && !iw_a_seen);
as_illegal_write_synthetic_b: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    iw_active && !iw_excluded && o_axi_bvalid |->
    !iw_b_seen && iw_count == iw_expected && o_axi_bresp == 2'b10 && o_axi_bid == iw_id);
// Count the illegal-AW event in the absence of any separate WLAST error.
as_illegal_write_event_count: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    iw_active && !iw_excluded && iw_last_correct && iw_count == iw_expected && o_axi_bvalid |->
    !iw_event_extra && (iw_events + {1'b0, o_evt_axi_err_wr}) == 1);

wire iw_covered;
assign iw_covered = tag_cover_closed && iw_active && !iw_excluded && iw_b_seen &&
    iw_count == iw_expected && iw_last_correct && !iw_a_seen && !o_tl_a_valid &&
    iw_events == 1 && !o_evt_axi_err_wr;
c_illegal_aw_reserved: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    iw_covered && iw_kind == 6'b000001 && iw_expected == 2);
c_illegal_aw_size: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    iw_covered && iw_kind == 6'b000010 && iw_expected == 2);
c_illegal_aw_wrap_length: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    iw_covered && iw_kind == 6'b000100 && iw_expected == 3);
c_illegal_aw_wrap_alignment: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    iw_covered && iw_kind == 6'b001000 && iw_expected == 2);
`ifdef Q3A_ILLEGAL_FIXED_WRITE_DIRECTED
// Directed witness only. These drivers select one invalid FIXED burst and
// remove unrelated traffic and backpressure from the cover search.
am_illegal_fixed_write_inputs: assume property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    !i_axi_arvalid && !i_tl_d_valid && i_axi_bready && i_tl_a_ready &&
    i_axi_awvalid == !iw_active && i_axi_awburst == 2'b00 && i_axi_awlen == 16 &&
    i_axi_awsize == $clog2(PARA_DATA_W / 8) && i_axi_awaddr == '0 &&
    i_axi_awid == '0 && i_axi_wdata == '0 && (&i_axi_wstrb) &&
    (i_axi_wvalid == (iw_count < 17)) && (i_axi_wlast == (iw_count == 16)));
`endif
c_illegal_aw_fixed_length: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    iw_covered && iw_kind == 6'b010000 && iw_expected == 17);
c_illegal_aw_incr_4k: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    iw_covered && iw_kind == 6'b100000 && iw_expected == 2);
`endif

`ifdef Q3A_ILLEGAL_READ_ENV
// Classify the accepted AR from AXI attributes and monitor one isolated burst.
wire [31:0] ir_bytes, ir_mask, ir_aligned_page, ir_beats, ir_end;
wire [5:0] ir_causes;
wire ir_ar, ir_r, ir_alone;
logic [5:0] ir_kind;
logic ir_active, ir_excluded, ir_a_seen, ir_event_extra;
logic [1:0] ir_events;
logic [8:0] ir_expected, ir_count;
logic [PARA_AXI_ID_W-1:0] ir_id;

assign ir_bytes = 32'd1 << i_axi_arsize;
assign ir_mask = ir_bytes - 32'd1;
assign ir_aligned_page = {20'd0, i_axi_araddr[11:0]} & ~ir_mask;
assign ir_beats = {24'd0, i_axi_arlen} + 32'd1;
assign ir_end = ir_aligned_page + (ir_beats << i_axi_arsize);
assign ir_causes[0] = i_axi_arburst == 2'b11;
assign ir_causes[1] = ir_bytes > PARA_DATA_W / 8;
assign ir_causes[2] = i_axi_arburst == 2'b10 &&
    !(ir_beats == 2 || ir_beats == 4 || ir_beats == 8 || ir_beats == 16);
assign ir_causes[3] = i_axi_arburst == 2'b10 && (({20'd0, i_axi_araddr[11:0]} & ir_mask) != 0);
assign ir_causes[4] = i_axi_arburst == 2'b00 && ir_beats > 16;
assign ir_causes[5] = i_axi_arburst == 2'b01 && ir_end > 4096;
assign ir_ar = i_axi_arvalid && o_axi_arready;
assign ir_r = o_axi_rvalid && i_axi_rready;
assign ir_alone = !(i_axi_awvalid && o_axi_awready) && !(i_axi_wvalid && o_axi_wready);

always_ff @(posedge i_clk_main, negedge i_rst_n_main) begin
    if (!i_rst_n_main) begin
        ir_active <= 1'b0;
        ir_excluded <= 1'b0;
        ir_a_seen <= 1'b0;
        ir_event_extra <= 1'b0;
        ir_events <= '0;
        ir_kind <= '0;
        ir_expected <= '0;
        ir_count <= '0;
        ir_id <= '0;
    end else if (!ir_excluded) begin
        if (!ir_active && axi_ingress_handshake) begin
            if (ir_ar && ir_alone && (|ir_causes)) begin
                ir_active <= 1'b1;
                ir_expected <= {1'b0, i_axi_arlen} + 9'd1;
                ir_kind <= ir_causes;
                ir_id <= i_axi_arid;
                ir_a_seen <= o_tl_a_valid;
                ir_events <= {1'b0, o_evt_axi_err_rd};
            end else ir_excluded <= 1'b1;
        end else if (ir_active) begin
            if (axi_ingress_handshake) ir_excluded <= 1'b1;
            if (o_tl_a_valid) ir_a_seen <= 1'b1;
            if (ir_r && ir_count < 9'd257) ir_count <= ir_count + 9'd1;
            if (o_evt_axi_err_rd) begin
                if (ir_events == 2) ir_event_extra <= 1'b1;
                else ir_events <= ir_events + 2'd1;
            end
        end
    end
end

as_illegal_read_no_tl_request: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    ir_active && !ir_excluded |-> !o_tl_a_valid && !ir_a_seen);
as_illegal_read_synthetic_r: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    ir_active && !ir_excluded && o_axi_rvalid |->
    ir_count < ir_expected && o_axi_rdata == '0 && o_axi_rresp == 2'b10 &&
    o_axi_rid == ir_id && o_axi_rlast == (ir_count == ir_expected - 9'd1));
as_illegal_read_event_count: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    ir_active && !ir_excluded |->
    !ir_event_extra && ir_events <= 1 && !(ir_events == 1 && o_evt_axi_err_rd) &&
    ((ir_count != ir_expected) || ir_events == 1 || o_evt_axi_err_rd));

wire ir_covered;
assign ir_covered = tag_cover_closed && ir_active && !ir_excluded &&
    ir_count == ir_expected && !ir_a_seen && !o_tl_a_valid &&
    ir_events == 1 && !o_evt_axi_err_rd;
c_illegal_ar_reserved: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    ir_covered && ir_kind == 6'b000001 && ir_expected == 2);
c_illegal_ar_size: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    ir_covered && ir_kind == 6'b000010 && ir_expected == 2);
c_illegal_ar_wrap_length: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    ir_covered && ir_kind == 6'b000100 && ir_expected == 3);
c_illegal_ar_wrap_alignment: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    ir_covered && ir_kind == 6'b001000 && ir_expected == 2);
c_illegal_ar_fixed_length: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    ir_covered && ir_kind == 6'b010000 && ir_expected == 17);
c_illegal_ar_incr_4k: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    ir_covered && ir_kind == 6'b100000 && ir_expected == 2);
`endif

`ifdef Q3A_READ_BURST_ENV
// Use each accepted AXI length for the beat budget. A second accepted
// transaction ends this isolated scenario without constraining the DUT.
localparam int READ_BURST_BYTES = PARA_DATA_W / 8;
localparam int READ_BURST_SIZE = $clog2(READ_BURST_BYTES);
logic burst_read_active, burst_read_done;
logic [8:0] burst_read_expected, burst_read_a_count, burst_read_d_count, burst_read_r_count;
logic [PARA_ADDR_W-1:0] burst_read_next_addr;
`ifdef Q3A_READ_GEOMETRY_ENV
logic [PARA_ADDR_W-1:0] rg_first_addr, rg_wrap_mask;
logic [2:0] rg_size;
logic [1:0] rg_kind;
logic rg_wrap_seen;
wire [31:0] rg_ar_bytes, rg_ar_span, rg_ar_page, rg_ar_beats, rg_lo_lane, rg_hi_lane;
wire [PARA_ADDR_W-1:0] rg_bytes, rg_aligned, rg_linear_next, rg_wrapped_next;
wire [LPARA_STRB_W-1:0] rg_mask;
assign rg_ar_bytes = 32'd1 << i_axi_arsize;
assign rg_ar_beats = 32'(i_axi_arlen) + 32'd1;
assign rg_ar_span = rg_ar_beats << i_axi_arsize;
assign rg_ar_page = {20'd0, i_axi_araddr[11:0]} & ~(rg_ar_bytes - 32'd1);
assign rg_bytes = PARA_ADDR_W'(1) << rg_size;
assign rg_aligned = burst_read_next_addr & ~(rg_bytes - PARA_ADDR_W'(1));
assign rg_linear_next = rg_aligned + rg_bytes;
assign rg_wrapped_next = (rg_aligned & ~rg_wrap_mask) | (rg_linear_next & rg_wrap_mask);
assign rg_lo_lane = 32'(burst_read_next_addr & PARA_ADDR_W'(READ_BURST_BYTES - 1));
assign rg_hi_lane = 32'(rg_aligned & PARA_ADDR_W'(READ_BURST_BYTES - 1)) + 32'(rg_bytes);
for (genvar lane = 0; lane < LPARA_STRB_W; lane = lane + 1) begin : g_read_lane
    assign rg_mask[lane] = lane >= rg_lo_lane && lane < rg_hi_lane;
end
`endif
logic [PARA_AXI_ID_W-1:0] burst_read_id;
logic burst_read_ar_lock;
wire burst_read_start, burst_read_ar, burst_read_a, burst_read_d, burst_read_r;

assign burst_read_ar = i_axi_arvalid && o_axi_arready;
`ifdef Q3A_READ_GEOMETRY_ENV
assign burst_read_start = burst_read_ar && !(i_axi_awvalid && o_axi_awready) &&
    !(i_axi_wvalid && o_axi_wready) && i_axi_arsize <= READ_BURST_SIZE &&
    ((i_axi_arburst == 2'b00 && rg_ar_beats <= 16) ||
     (i_axi_arburst == 2'b01 && rg_ar_page + rg_ar_span <= 4096) ||
     (i_axi_arburst == 2'b10 &&
      (rg_ar_beats == 2 || rg_ar_beats == 4 || rg_ar_beats == 8 || rg_ar_beats == 16) &&
      (i_axi_araddr & PARA_ADDR_W'(rg_ar_bytes - 1)) == 0));
`else
assign burst_read_start = burst_read_ar && !(i_axi_awvalid && o_axi_awready) &&
    !(i_axi_wvalid && o_axi_wready) && i_axi_arburst == 2'b01 &&
    i_axi_arsize == READ_BURST_SIZE &&
    (i_axi_araddr & (READ_BURST_BYTES - 1)) == 0 &&
    (32'(i_axi_araddr[11:0]) + ((32'(i_axi_arlen) + 32'd1) << READ_BURST_SIZE)) <= 32'd4096;
`endif
assign burst_read_a = tag_a_fire;
assign burst_read_d = tag_d_fire;
assign burst_read_r = o_axi_rvalid && i_axi_rready;

always_ff @(posedge i_clk_main, negedge i_rst_n_main) begin
    if (!i_rst_n_main) begin
        burst_read_active <= 1'b0;
        burst_read_done <= 1'b0;
        burst_read_expected <= '0;
        burst_read_a_count <= '0;
        burst_read_d_count <= '0;
        burst_read_r_count <= '0;
        burst_read_next_addr <= '0;
`ifdef Q3A_READ_GEOMETRY_ENV
        rg_first_addr <= '0;
        rg_wrap_mask <= '0;
        rg_size <= '0;
        rg_kind <= '0;
        rg_wrap_seen <= 1'b0;
`endif
        burst_read_id <= '0;
        burst_read_ar_lock <= 1'b0;
    end else if (!burst_read_done) begin
        if (!burst_read_active && axi_ingress_handshake) begin
            if (burst_read_start && !burst_read_a && !burst_read_d && !burst_read_r) begin
                burst_read_active <= 1'b1;
                burst_read_expected <= {1'b0, i_axi_arlen} + 9'd1;
                burst_read_next_addr <= i_axi_araddr;
`ifdef Q3A_READ_GEOMETRY_ENV
                rg_first_addr <= i_axi_araddr;
                rg_wrap_mask <= PARA_ADDR_W'(rg_ar_span - 1);
                rg_size <= i_axi_arsize;
                rg_kind <= i_axi_arburst;
`endif
                burst_read_id <= i_axi_arid;
                burst_read_ar_lock <= i_axi_arlock;
            end else burst_read_done <= 1'b1;
        end else if (burst_read_active) begin
            if (axi_ingress_handshake) begin
                burst_read_active <= 1'b0;
                burst_read_done <= 1'b1;
            end
            if (burst_read_a) begin
                burst_read_a_count <= burst_read_a_count + 9'd1;
`ifdef Q3A_READ_GEOMETRY_ENV
                case (rg_kind)
                    2'b01: burst_read_next_addr <= rg_linear_next;
                    2'b10: begin
                        burst_read_next_addr <= rg_wrapped_next;
                        if (burst_read_next_addr < rg_first_addr) rg_wrap_seen <= 1'b1;
                    end
                    default: ;
                endcase
`else
                burst_read_next_addr <= burst_read_next_addr + PARA_ADDR_W'(READ_BURST_BYTES);
`endif
            end
            if (burst_read_d) burst_read_d_count <= burst_read_d_count + 9'd1;
            if (burst_read_r) burst_read_r_count <= burst_read_r_count + 9'd1;
        end
    end
end

`ifdef Q3A_READ_GEOMETRY_ENV
as_read_burst_geometry: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    burst_read_active && burst_read_a |->
    burst_read_a_count < burst_read_expected && o_tl_a_opcode == 3'h4 &&
    o_tl_a_size == rg_size && o_tl_a_addr == rg_aligned && o_tl_a_mask == rg_mask);
wire rg_done;
assign rg_done = tag_cover_closed && burst_read_active &&
    burst_read_a_count == burst_read_expected && burst_read_d_count == burst_read_expected &&
    burst_read_r_count == burst_read_expected;
c_read_fixed_unaligned: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    rg_done && rg_kind == 2'b00 && burst_read_expected == 4 && rg_size == 1 && rg_first_addr[0]);
c_read_incr_unaligned: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    rg_done && rg_kind == 2'b01 && burst_read_expected == 4 && rg_size == 1 && rg_first_addr[0]);
c_read_wrap_four: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    rg_done && rg_kind == 2'b10 && burst_read_expected == 4 && rg_size == 1 && rg_wrap_seen);
c_read_wrap_eight: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    rg_done && rg_kind == 2'b10 && burst_read_expected == 8 && rg_size == 1 && rg_wrap_seen);
`else
as_burst_read_get_count_address: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    burst_read_active && burst_read_a |->
    burst_read_a_count < burst_read_expected && o_tl_a_opcode == 3'h4 &&
    o_tl_a_size == READ_BURST_SIZE && o_tl_a_addr == burst_read_next_addr);
`endif
as_burst_read_count_id_last: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    burst_read_active && o_axi_rvalid |->
    burst_read_r_count < burst_read_expected && burst_read_r_count < burst_read_d_count &&
    o_axi_rid == burst_read_id && o_axi_rlast == (burst_read_r_count == burst_read_expected - 9'd1));

`ifndef Q3A_READ_GEOMETRY_ENV
c_burst_read_four_beats: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    tag_cover_closed && burst_read_active && burst_read_expected == 9'd4 &&
    burst_read_a_count == 9'd4 && burst_read_d_count == 9'd4 && burst_read_r_count == 9'd4);
c_burst_read_eight_beats: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    tag_cover_closed && burst_read_active && burst_read_expected == 9'd8 &&
    burst_read_a_count == 9'd8 && burst_read_d_count == 9'd8 && burst_read_r_count == 9'd8);
`endif
// Record each accepted A tag and fill its beat entry on D completion.
// The tag can be reused only after that entry has captured its response.
wire [3:0] rb_result_matches, rb_beat_error, rb_bad_payload_nonzero;
for (genvar beat = 0; beat < 4; beat = beat + 1) begin : g_read_error_beat
    logic issued_q, complete_q, error_q, bad_payload_nonzero_q;
    logic [PARA_TL_SRC_W-1:0] tag_q;
    logic [PARA_DATA_W-1:0] data_q;
    always_ff @(posedge i_clk_main, negedge i_rst_n_main) begin
        if (!i_rst_n_main) begin
            issued_q <= 1'b0;
            complete_q <= 1'b0;
            error_q <= 1'b0;
            bad_payload_nonzero_q <= 1'b0;
            tag_q <= '0;
            data_q <= '0;
        end else if (burst_read_active && burst_read_expected <= 4) begin
            if (burst_read_a && o_tl_a_opcode == 3'h4 && burst_read_a_count == beat) begin
                issued_q <= 1'b1;
                tag_q <= o_tl_a_src;
            end
            if (burst_read_d && issued_q && !complete_q && i_tl_d_src == tag_q) begin
                complete_q <= 1'b1;
                error_q <= i_tl_d_err || tag_d_wrong_opcode;
                data_q <= i_tl_d_data;
                bad_payload_nonzero_q <= i_tl_d_err && i_tl_d_data != '0;
            end
        end
    end
    assign rb_beat_error[beat] = error_q;
    assign rb_bad_payload_nonzero[beat] = bad_payload_nonzero_q;
    assign rb_result_matches[beat] = burst_read_r_count == beat && complete_q &&
        ((error_q && o_axi_rresp == 2'b10 && o_axi_rdata == '0) ||
         (!error_q && o_axi_rresp == 2'b00 && o_axi_rdata == data_q));
end

as_read_d_error_data_and_status: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    burst_read_active && burst_read_expected <= 4 && o_axi_rvalid |-> |rb_result_matches);
c_read_exclusive_normal_okay: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    tag_cover_closed && burst_read_active && burst_read_ar_lock && burst_read_expected == 1 &&
    burst_read_a_count == 1 && burst_read_d_count == 1 && burst_read_r_count == 0 &&
    burst_read_r && !rb_beat_error[0] && rb_result_matches[0] &&
    o_axi_rlast && o_axi_rid == burst_read_id);
wire rb_four_completed;
assign rb_four_completed = tag_cover_closed && burst_read_active && burst_read_expected == 4 &&
    burst_read_a_count == 4 && burst_read_d_count == 4 && burst_read_r_count == 4;
c_read_d_error_first: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    rb_four_completed && rb_beat_error == 4'b0001 && rb_bad_payload_nonzero[0]);
c_read_d_error_middle: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    rb_four_completed && rb_beat_error == 4'b0010 && rb_bad_payload_nonzero[1]);
c_read_d_error_last: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    rb_four_completed && rb_beat_error == 4'b1000 && rb_bad_payload_nonzero[3]);

`ifdef Q3A_D_BAD_OPCODE_ENV
c_read_wrong_d_opcode: cover property (@(posedge i_clk_main)
    (i_rst_n_main && burst_read_active && burst_read_expected == 1 &&
     burst_read_d && tag_d_wrong_opcode && i_tl_d_opcode == 3'h0 &&
     !i_tl_d_err && i_tl_d_data != '0)
    ##1 (i_rst_n_main && tag_cover_closed && burst_read_active && burst_read_r &&
         o_axi_rresp == 2'b10 && o_axi_rdata == '0 && o_axi_rlast &&
         o_axi_rid == burst_read_id && o_evt_bad_resp && !o_evt_orphan_resp));
`endif
`endif

`ifdef Q3A_SAME_ID_REVERSE_ENV
// Two bursts: first has two beats and second has one. The D device
// answers in reverse issue order. The default uses a common AXI ID;
// the distinct-ID write case can demonstrate overtaking.
`ifdef Q3A_SAME_ID_REVERSE_WRITE
localparam bit SAME_WR = 1'b1;
`else
localparam bit SAME_WR = 1'b0;
`endif
localparam logic [PARA_ADDR_W-1:0] SAME_ADDR0 = PARA_ADDR_W'(32'h100);
localparam logic [PARA_ADDR_W-1:0] SAME_ADDR1 = SAME_ADDR0 + PARA_ADDR_W'(LPARA_STRB_W);
localparam logic [PARA_ADDR_W-1:0] SAME_ADDR2 = PARA_ADDR_W'(32'h200);
localparam logic [PARA_DATA_W-1:0] SAME_DATA0 = PARA_DATA_W'(32'h4653_0001);
localparam logic [PARA_DATA_W-1:0] SAME_DATA1 = PARA_DATA_W'(32'h4653_0002);
localparam logic [PARA_DATA_W-1:0] SAME_DATA2 = PARA_DATA_W'(32'h4653_0003);
logic same_online, same_response_stalled;
logic [1:0] same_address_count, same_write_count, same_d_count, same_return_count;
logic [2:0] same_a_seen;
logic [2:0][PARA_TL_SRC_W-1:0] same_tag;
wire same_addr_valid, same_address_fire, same_response_valid, same_response_ready;
wire [PARA_ADDR_W-1:0] same_address_payload;
wire [2:0] same_addr_matches;
wire [PARA_TL_SRC_W-1:0] same_d_tag;
wire [PARA_DATA_W-1:0] same_d_payload;
`ifdef Q3A_SAME_ID_ERROR_EARLIER
localparam bit SAME_ERROR_EARLIER = 1'b1;
`else
localparam bit SAME_ERROR_EARLIER = 1'b0;
`endif
`ifdef Q3A_REVERSE_WRITE_DISTINCT_IDS
localparam bit SAME_DISTINCT_WRITE_IDS = 1'b1;
`else
localparam bit SAME_DISTINCT_WRITE_IDS = 1'b0;
`endif
assign same_addr_valid = same_online && same_address_count < 2;
assign same_address_fire = SAME_WR ? (i_axi_awvalid && o_axi_awready) :
                                      (i_axi_arvalid && o_axi_arready);
assign same_address_payload = same_address_count == 0 ? SAME_ADDR0 : SAME_ADDR2;
assign same_response_valid = SAME_WR ? o_axi_bvalid : o_axi_rvalid;
assign same_response_ready = SAME_WR ? i_axi_bready : i_axi_rready;
assign same_addr_matches = {o_tl_a_addr == SAME_ADDR2, o_tl_a_addr == SAME_ADDR1,
                            o_tl_a_addr == SAME_ADDR0};
assign same_d_tag = same_d_count == 0 ? same_tag[2] : same_d_count == 1 ? same_tag[1] : same_tag[0];
assign same_d_payload = same_d_count == 0 ? SAME_DATA2 : same_d_count == 1 ? SAME_DATA1 : SAME_DATA0;
always_ff @(posedge i_clk_main or negedge i_rst_n_main) begin
    if (!i_rst_n_main) begin
        same_online <= 1'b0;
        same_address_count <= '0;
        same_write_count <= '0;
        same_d_count <= '0;
        same_return_count <= '0;
        same_response_stalled <= 1'b0;
    end else begin
        same_online <= 1'b1;
        if (same_address_fire) same_address_count <= same_address_count + 2'd1;
        if (i_axi_wvalid && o_axi_wready) same_write_count <= same_write_count + 2'd1;
        if (tag_d_fire) same_d_count <= same_d_count + 2'd1;
        if (same_response_valid && same_response_ready && same_return_count != 3)
            same_return_count <= same_return_count + 2'd1;
        if (same_response_valid && !same_response_ready) same_response_stalled <= 1'b1;
    end
end
for (genvar beat = 0; beat < 3; beat = beat + 1) begin : g_same_id_tag
    always_ff @(posedge i_clk_main or negedge i_rst_n_main) begin
        if (!i_rst_n_main) begin
            same_a_seen[beat] <= 1'b0;
            same_tag[beat] <= '0;
        end else if (tag_a_fire && same_addr_matches[beat] && !same_a_seen[beat]) begin
            same_a_seen[beat] <= 1'b1;
            same_tag[beat] <= o_tl_a_src;
        end
    end
end
as_same_id_known_manager: assume property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    i_tl_a_ready && i_axi_arvalid == (!SAME_WR && same_addr_valid) &&
    i_axi_awvalid == (SAME_WR && same_addr_valid) &&
    i_axi_wvalid == (SAME_WR && same_online && same_write_count < 3) &&
    (!i_axi_arvalid || (i_axi_arid == '0 && i_axi_arburst == 2'b01 &&
      i_axi_arsize == $clog2(LPARA_STRB_W) && i_axi_arlen == (same_address_count == 0 ? 8'd1 : 8'd0) &&
      i_axi_araddr == same_address_payload)) &&
    (!i_axi_awvalid || (i_axi_awid == PARA_AXI_ID_W'(SAME_DISTINCT_WRITE_IDS && same_address_count != 0) &&
      i_axi_awburst == 2'b01 &&
      i_axi_awsize == $clog2(LPARA_STRB_W) && i_axi_awlen == (same_address_count == 0 ? 8'd1 : 8'd0) &&
      i_axi_awaddr == same_address_payload)) &&
    (!i_axi_wvalid || ((&i_axi_wstrb) && i_axi_wlast == (same_write_count != 0))));
as_same_id_reverse_device: assume property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    i_tl_d_valid == ((&same_a_seen) && same_d_count < 3 &&
        (!SAME_DISTINCT_WRITE_IDS || same_d_count == 0 || same_return_count != 0)) &&
    (!i_tl_d_valid || (i_tl_d_opcode == (SAME_WR ? 3'h0 : 3'h1) && i_tl_d_src == same_d_tag &&
      i_tl_d_data == same_d_payload && i_tl_d_err == (SAME_WR && same_d_count == (SAME_ERROR_EARLIER ? 2 : 0)))));
as_same_id_request_set: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    tag_a_fire |-> (|(same_addr_matches & ~same_a_seen)) &&
       o_tl_a_opcode == (SAME_WR ? 3'h0 : 3'h4));
`ifdef Q3A_REVERSE_WRITE_DISTINCT_IDS
logic later_b_preceded_older_completion;
always_ff @(posedge i_clk_main or negedge i_rst_n_main) begin
    if (!i_rst_n_main) later_b_preceded_older_completion <= 1'b0;
    else if (same_return_count == 0 && same_d_count == 1 &&
             o_axi_bvalid && i_axi_bready && o_axi_bid == PARA_AXI_ID_W'(1) && o_axi_bresp == 2'b00)
        later_b_preceded_older_completion <= 1'b1;
end
c_distinct_id_write_b_overtakes_incomplete_older: cover property (@(posedge i_clk_main)
    disable iff (!i_rst_n_main)
    tag_cover_closed && later_b_preceded_older_completion && same_d_count == 3 && same_return_count == 1 &&
    o_axi_bvalid && i_axi_bready && o_axi_bid == '0 && o_axi_bresp == 2'b10);
`else
wire same_expected_read, same_expected_write;
assign same_expected_read = same_d_count == 3 && o_axi_rid == '0 && o_axi_rresp == 0 &&
    ((same_return_count == 0 && !o_axi_rlast && o_axi_rdata == SAME_DATA0) ||
     (same_return_count == 1 && o_axi_rlast && o_axi_rdata == SAME_DATA1) ||
     (same_return_count == 2 && o_axi_rlast && o_axi_rdata == SAME_DATA2));
assign same_expected_write = same_d_count == 3 && o_axi_bid == '0 &&
    ((same_return_count == 0 && o_axi_bresp == (SAME_ERROR_EARLIER ? 2'b10 : 2'b00)) ||
     (same_return_count == 1 && o_axi_bresp == (SAME_ERROR_EARLIER ? 2'b00 : 2'b10)));
as_same_id_reverse_responses_in_axi_order: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    SAME_WR ? (!o_axi_rvalid && (!o_axi_bvalid || same_expected_write)) :
              (!o_axi_bvalid && (!o_axi_rvalid || same_expected_read)));
c_same_id_reversed_bursts_complete: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    tag_cover_closed && same_response_stalled && same_response_valid && same_response_ready &&
    (SAME_WR ? (same_return_count == 1 && same_expected_write) :
               (same_return_count == 2 && same_expected_read)));
`endif
`endif

`ifdef Q3A_READ_ORDER_ENV
// Two single-beat reads from an empty epoch. Distinct aligned addresses
// identify the TileLink requests without depending on request issue order.
logic [1:0] order_ar_count;
logic order_stop, order_a0_seen, order_a1_seen, order_d0_seen, order_d1_seen;
logic order_r0_seen, order_r1_seen, order_later_returned_first;
logic [PARA_ADDR_W-1:0] order_addr0, order_addr1;
logic [PARA_AXI_ID_W-1:0] order_id0, order_id1;
logic [PARA_TL_SRC_W-1:0] order_tag0, order_tag1;
logic [PARA_DATA_W-1:0] order_data0, order_data1;
wire order_ar, order_clean_ar, order_a0, order_a1, order_clean_d;
wire order_d0, order_d1, order_active, order_r0, order_r1;

assign order_ar = i_axi_arvalid && o_axi_arready;
assign order_clean_ar = i_axi_arlen == 0 && i_axi_arburst == 2'b01 &&
    i_axi_arsize == $clog2(PARA_DATA_W / 8) &&
    (i_axi_araddr & ((PARA_DATA_W / 8) - 1)) == 0;
assign order_a0 = order_ar_count >= 1 && tag_a_fire && o_tl_a_opcode == 3'h4 &&
    o_tl_a_addr == order_addr0 && !order_a0_seen;
assign order_a1 = order_ar_count == 2 && tag_a_fire && o_tl_a_opcode == 3'h4 &&
    o_tl_a_addr == order_addr1 && !order_a1_seen;
assign order_clean_d = order_a0_seen && order_a1_seen && order_tag0 != order_tag1 &&
    !i_tl_d_err && i_tl_d_opcode == 3'h1;
assign order_d0 = tag_d_fire && order_clean_d && i_tl_d_src == order_tag0 &&
    order_d1_seen && !order_d0_seen;
assign order_d1 = tag_d_fire && order_clean_d && i_tl_d_src == order_tag1 && !order_d1_seen;
assign order_active = !order_stop && order_d1_seen && !(order_r0_seen && order_r1_seen);
assign order_r0 = order_d0_seen && !order_r0_seen && o_axi_rid == order_id0 &&
    o_axi_rdata == order_data0 && o_axi_rresp == 2'b00 && o_axi_rlast;
assign order_r1 = !order_r1_seen && o_axi_rid == order_id1 &&
    o_axi_rdata == order_data1 && o_axi_rresp == 2'b00 && o_axi_rlast;

always_ff @(posedge i_clk_main, negedge i_rst_n_main) begin
    if (!i_rst_n_main) begin
        order_ar_count <= '0;
        order_stop <= 1'b0;
        order_a0_seen <= 1'b0;
        order_a1_seen <= 1'b0;
        order_d0_seen <= 1'b0;
        order_d1_seen <= 1'b0;
        order_r0_seen <= 1'b0;
        order_r1_seen <= 1'b0;
        order_later_returned_first <= 1'b0;
        order_addr0 <= '0;
        order_addr1 <= '0;
        order_id0 <= '0;
        order_id1 <= '0;
        order_tag0 <= '0;
        order_tag1 <= '0;
        order_data0 <= '0;
        order_data1 <= '0;
    end else if (!order_stop) begin
        if ((i_axi_awvalid && o_axi_awready) || (i_axi_wvalid && o_axi_wready) ||
            (tag_a_fire && !(order_a0 || order_a1)) ||
            (tag_d_fire && !(order_d0 || order_d1)))
            order_stop <= 1'b1;
        if (order_ar) begin
            if (order_clean_ar && order_ar_count == 0) begin
                order_addr0 <= i_axi_araddr;
                order_id0 <= i_axi_arid;
                order_ar_count <= 1;
            end else if (order_clean_ar && order_ar_count == 1 && i_axi_araddr != order_addr0) begin
                order_addr1 <= i_axi_araddr;
                order_id1 <= i_axi_arid;
                order_ar_count <= 2;
            end else order_stop <= 1'b1;
        end
        if (order_a0) begin
            order_a0_seen <= 1'b1;
            order_tag0 <= o_tl_a_src;
        end
        if (order_a1) begin
            order_a1_seen <= 1'b1;
            order_tag1 <= o_tl_a_src;
        end
        if (order_d1) begin
            order_d1_seen <= 1'b1;
            order_data1 <= i_tl_d_data;
        end
        if (order_d0) begin
            order_d0_seen <= 1'b1;
            order_data0 <= i_tl_d_data;
        end
        if (order_active && o_axi_rvalid && i_axi_rready) begin
            if (order_r0 && (!order_r1 || order_id0 == order_id1))
                order_r0_seen <= 1'b1;
            else if (order_r1 && (order_id0 != order_id1 || order_r0_seen)) begin
                order_r1_seen <= 1'b1;
                if (!order_d0_seen && !order_d0) order_later_returned_first <= 1'b1;
            end
        end
    end
end

as_order_two_reads_same_id: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    order_active && order_id0 == order_id1 && o_axi_rvalid |->
    ((!order_r0_seen && order_r0) || (order_r0_seen && order_r1)));
as_order_two_reads_distinct_id: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    order_active && order_id0 != order_id1 && o_axi_rvalid |-> order_r0 || order_r1);
c_order_two_reads_same_id_reverse_d: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    tag_cover_closed && !order_stop && order_id0 == order_id1 &&
    order_r0_seen && order_r1_seen && order_data0 != order_data1);
c_order_two_reads_distinct_id_overtake: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    tag_cover_closed && !order_stop && order_id0 != order_id1 &&
    order_r0_seen && order_r1_seen && order_later_returned_first);

`endif
`endif

// Once an AXI R burst has begun, the ID is locked through the RLAST
// handshake, including valid beats held by backpressure.
logic r_burst_active;
logic [PARA_AXI_ID_W-1:0] r_burst_id;
always_ff @(posedge i_clk_main or negedge i_rst_n_main) begin
    if (!i_rst_n_main) begin
        r_burst_active <= 1'b0;
        r_burst_id <= '0;
    end else if (o_axi_rvalid && i_axi_rready) begin
        if (!r_burst_active) r_burst_id <= o_axi_rid;
        r_burst_active <= !o_axi_rlast;
    end
end
as_r_burst_id_locked: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    r_burst_active && o_axi_rvalid |-> o_axi_rid == r_burst_id);

`ifdef Q3A_READ_INTERLEAVE_ENV
// Scenario with three distinct data tokens: two beats of ID 0 and one
// beat of ID 1. TL-UL completes ID 1 before completing the tail of ID 0.
localparam logic [PARA_ADDR_W-1:0] INTERLEAVE_ADDR0 = PARA_ADDR_W'(32'h100);
localparam logic [PARA_ADDR_W-1:0] INTERLEAVE_ADDR1 = INTERLEAVE_ADDR0 + PARA_ADDR_W'(LPARA_STRB_W);
localparam logic [PARA_ADDR_W-1:0] INTERLEAVE_ADDR2 = PARA_ADDR_W'(32'h200);
localparam logic [PARA_DATA_W-1:0] INTERLEAVE_DATA0 = PARA_DATA_W'(32'hAA950011);
localparam logic [PARA_DATA_W-1:0] INTERLEAVE_DATA1 = PARA_DATA_W'(32'hAA950022);
localparam logic [PARA_DATA_W-1:0] INTERLEAVE_DATA2 = PARA_DATA_W'(32'hBB6A0033);
logic [1:0] interleave_ar_count, interleave_d_count, interleave_r_count;
logic [2:0] interleave_a_seen;
logic [PARA_TL_SRC_W-1:0] interleave_tag0, interleave_tag1, interleave_tag2;
logic interleave_head_seen, interleave_waiting_tail, interleave_tail_stalled;
wire interleave_a0, interleave_a1, interleave_a2;
assign interleave_a0 = interleave_ar_count >= 1 && !interleave_a_seen[0] &&
    o_tl_a_addr == INTERLEAVE_ADDR0;
assign interleave_a1 = interleave_ar_count >= 1 && !interleave_a_seen[1] &&
    o_tl_a_addr == INTERLEAVE_ADDR1;
assign interleave_a2 = interleave_ar_count == 2 && !interleave_a_seen[2] &&
    o_tl_a_addr == INTERLEAVE_ADDR2;

as_interleave_inputs_read_only: assume property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    !i_axi_awvalid && !i_axi_wvalid);
as_interleave_ar_shape: assume property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    i_axi_arvalid |-> i_axi_arburst == 2'b01 && i_axi_arsize == $clog2(LPARA_STRB_W) &&
    ((interleave_ar_count == 0 && i_axi_arid == '0 && i_axi_arlen == 1 &&
      i_axi_araddr == INTERLEAVE_ADDR0) ||
     (interleave_ar_count == 1 && i_axi_arid == PARA_AXI_ID_W'(1) && i_axi_arlen == 0 &&
      i_axi_araddr == INTERLEAVE_ADDR2)));
as_interleave_d_order: assume property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    i_tl_d_valid |-> (&interleave_a_seen) && !i_tl_d_err && i_tl_d_opcode == 3'h1 &&
    ((interleave_d_count == 0 && i_tl_d_src == interleave_tag0 &&
      i_tl_d_data == INTERLEAVE_DATA0) ||
     (interleave_d_count == 1 && interleave_r_count == 1 &&
      i_tl_d_src == interleave_tag2 && i_tl_d_data == INTERLEAVE_DATA2) ||
     (interleave_d_count == 2 && i_tl_d_src == interleave_tag1 &&
      i_tl_d_data == INTERLEAVE_DATA1)));

always_ff @(posedge i_clk_main or negedge i_rst_n_main) begin
    if (!i_rst_n_main) begin
        interleave_ar_count <= '0;
        interleave_d_count <= '0;
        interleave_r_count <= '0;
        interleave_a_seen <= '0;
        interleave_tag0 <= '0;
        interleave_tag1 <= '0;
        interleave_tag2 <= '0;
        interleave_head_seen <= 1'b0;
        interleave_waiting_tail <= 1'b0;
        interleave_tail_stalled <= 1'b0;
    end else begin
        if (i_axi_arvalid && o_axi_arready) interleave_ar_count <= interleave_ar_count + 2'd1;
        if (tag_a_fire && interleave_a0) begin
            interleave_a_seen[0] <= 1'b1;
            interleave_tag0 <= o_tl_a_src;
        end
        if (tag_a_fire && interleave_a1) begin
            interleave_a_seen[1] <= 1'b1;
            interleave_tag1 <= o_tl_a_src;
        end
        if (tag_a_fire && interleave_a2) begin
            interleave_a_seen[2] <= 1'b1;
            interleave_tag2 <= o_tl_a_src;
        end
        if (tag_d_fire) interleave_d_count <= interleave_d_count + 2'd1;
        if (o_axi_rvalid && i_axi_rready && interleave_r_count != 3)
            interleave_r_count <= interleave_r_count + 2'd1;
        if (interleave_r_count == 0 && o_axi_rvalid && i_axi_rready && !o_axi_rlast &&
            o_axi_rid == '0 && o_axi_rdata == INTERLEAVE_DATA0)
            interleave_head_seen <= 1'b1;
        if (interleave_d_count == 2 && !i_tl_d_valid && interleave_r_count == 1)
            interleave_waiting_tail <= 1'b1;
        if (interleave_r_count == 1 && o_axi_rvalid && !i_axi_rready && o_axi_rlast &&
            o_axi_rid == '0 && o_axi_rdata == INTERLEAVE_DATA1)
            interleave_tail_stalled <= 1'b1;
    end
end

as_interleave_expected_gets: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    tag_a_fire |-> o_tl_a_opcode == 3'h4 && (interleave_a0 || interleave_a1 || interleave_a2));
as_read_bursts_no_interleave: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    o_axi_rvalid |-> o_axi_rresp == 2'b00 &&
    ((interleave_r_count == 0 && interleave_d_count >= 1 && o_axi_rid == '0 &&
      o_axi_rdata == INTERLEAVE_DATA0 && !o_axi_rlast) ||
     (interleave_r_count == 1 && interleave_d_count == 3 && o_axi_rid == '0 &&
      o_axi_rdata == INTERLEAVE_DATA1 && o_axi_rlast) ||
     (interleave_r_count == 2 && interleave_d_count == 3 && o_axi_rid == PARA_AXI_ID_W'(1) &&
      o_axi_rdata == INTERLEAVE_DATA2 && o_axi_rlast)));
c_read_bursts_compete_with_tail_stall: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    interleave_ar_count == 2 && (&interleave_a_seen) && interleave_head_seen && interleave_waiting_tail &&
    interleave_tail_stalled && interleave_r_count == 2 && o_axi_rvalid && i_axi_rready &&
    o_axi_rid == PARA_AXI_ID_W'(1) && o_axi_rdata == INTERLEAVE_DATA2 && o_axi_rlast);
`endif

// Reachability goals are deliberately separate from proof claims.
c_axi_ar_accept: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    i_rst_n_main && i_axi_arvalid &&
    o_axi_arready);
c_axi_aw_accept: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    i_rst_n_main && i_axi_awvalid &&
    o_axi_awready);
c_axi_w_accept: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    i_rst_n_main && i_axi_wvalid &&
    o_axi_wready);
c_tl_a_get: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    i_rst_n_main && o_tl_a_valid &&
    o_tl_a_opcode == 3'h4 &&
    i_tl_a_ready);
c_tl_a_put: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    i_rst_n_main && o_tl_a_valid &&
    (o_tl_a_opcode == 3'h0 ||
     o_tl_a_opcode == 3'h1) &&
    i_tl_a_ready);
c_tl_a_stall: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    i_rst_n_main && o_tl_a_valid &&
    !i_tl_a_ready ##1
    (o_tl_a_valid && i_tl_a_ready &&
     (!i_axi_awvalid || o_axi_awready) && (!i_axi_wvalid || o_axi_wready) &&
     (!i_axi_arvalid || o_axi_arready)));
c_axi_r_stall: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    i_rst_n_main && o_axi_rvalid &&
    !i_axi_rready ##1
    o_axi_rvalid && i_axi_rready);
c_axi_b_stall: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
    i_rst_n_main && o_axi_bvalid &&
    !i_axi_bready ##1
    o_axi_bvalid && i_axi_bready);
c_reset_release: cover property (@(posedge i_clk_main)
    !i_rst_n_main ##1
    i_rst_n_main ##1
    o_tl_d_ready);
endmodule
