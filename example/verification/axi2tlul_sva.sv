// AI-GENERATED FORMAL CHECKS. Authored from the approved bridge specification,
// not copied from the DUT. RTL and verification source sets remain separate.
// Scope: one positive-edge clock, CFG-FORMAL (32-bit data, 4 slots/direction,
// 2 AXI IDs), Q3AFORMAL's documented SystemVerilog Assertions (SVA) subset.
// No asynchronous reset semantics, unbounded liveness, or all-parameter claim.

// Environment assumptions: each AXI Manager holds VALID and payload through a
// stall; reset may abort an in-flight channel. Assumptions are independent per
// AXI channel and do not constrain the TL-UL device, so malformed D responses
// remain available for explicit fault checks in future checker properties.
as_axi_aw_stable: assume property (@(posedge $root.m_vlsit_axi2tlul_top.i_clk_main)
    $root.m_vlsit_axi2tlul_top.i_rst_n_main &&
    $root.m_vlsit_axi2tlul_top.i_axi_awvalid &&
    !$root.m_vlsit_axi2tlul_top.o_axi_awready |=>
    !$root.m_vlsit_axi2tlul_top.i_rst_n_main ||
    ($root.m_vlsit_axi2tlul_top.i_axi_awvalid &&
     {$root.m_vlsit_axi2tlul_top.i_axi_awid,
      $root.m_vlsit_axi2tlul_top.i_axi_awaddr,
      $root.m_vlsit_axi2tlul_top.i_axi_awlen,
      $root.m_vlsit_axi2tlul_top.i_axi_awsize,
      $root.m_vlsit_axi2tlul_top.i_axi_awburst,
      $root.m_vlsit_axi2tlul_top.i_axi_awlock,
      $root.m_vlsit_axi2tlul_top.i_axi_awcache,
      $root.m_vlsit_axi2tlul_top.i_axi_awprot,
      $root.m_vlsit_axi2tlul_top.i_axi_awqos,
      $root.m_vlsit_axi2tlul_top.i_axi_awregion} ==
     $past({$root.m_vlsit_axi2tlul_top.i_axi_awid,
            $root.m_vlsit_axi2tlul_top.i_axi_awaddr,
            $root.m_vlsit_axi2tlul_top.i_axi_awlen,
            $root.m_vlsit_axi2tlul_top.i_axi_awsize,
            $root.m_vlsit_axi2tlul_top.i_axi_awburst,
            $root.m_vlsit_axi2tlul_top.i_axi_awlock,
            $root.m_vlsit_axi2tlul_top.i_axi_awcache,
            $root.m_vlsit_axi2tlul_top.i_axi_awprot,
            $root.m_vlsit_axi2tlul_top.i_axi_awqos,
            $root.m_vlsit_axi2tlul_top.i_axi_awregion})));

as_axi_w_stable: assume property (@(posedge $root.m_vlsit_axi2tlul_top.i_clk_main)
    $root.m_vlsit_axi2tlul_top.i_rst_n_main &&
    $root.m_vlsit_axi2tlul_top.i_axi_wvalid &&
    !$root.m_vlsit_axi2tlul_top.o_axi_wready |=>
    !$root.m_vlsit_axi2tlul_top.i_rst_n_main ||
    ($root.m_vlsit_axi2tlul_top.i_axi_wvalid &&
     {$root.m_vlsit_axi2tlul_top.i_axi_wdata,
      $root.m_vlsit_axi2tlul_top.i_axi_wstrb,
      $root.m_vlsit_axi2tlul_top.i_axi_wlast} ==
     $past({$root.m_vlsit_axi2tlul_top.i_axi_wdata,
            $root.m_vlsit_axi2tlul_top.i_axi_wstrb,
            $root.m_vlsit_axi2tlul_top.i_axi_wlast})));

as_axi_ar_stable: assume property (@(posedge $root.m_vlsit_axi2tlul_top.i_clk_main)
    $root.m_vlsit_axi2tlul_top.i_rst_n_main &&
    $root.m_vlsit_axi2tlul_top.i_axi_arvalid &&
    !$root.m_vlsit_axi2tlul_top.o_axi_arready |=>
    !$root.m_vlsit_axi2tlul_top.i_rst_n_main ||
    ($root.m_vlsit_axi2tlul_top.i_axi_arvalid &&
     {$root.m_vlsit_axi2tlul_top.i_axi_arid,
      $root.m_vlsit_axi2tlul_top.i_axi_araddr,
      $root.m_vlsit_axi2tlul_top.i_axi_arlen,
      $root.m_vlsit_axi2tlul_top.i_axi_arsize,
      $root.m_vlsit_axi2tlul_top.i_axi_arburst,
      $root.m_vlsit_axi2tlul_top.i_axi_arlock,
      $root.m_vlsit_axi2tlul_top.i_axi_arcache,
      $root.m_vlsit_axi2tlul_top.i_axi_arprot,
      $root.m_vlsit_axi2tlul_top.i_axi_arqos,
      $root.m_vlsit_axi2tlul_top.i_axi_arregion} ==
     $past({$root.m_vlsit_axi2tlul_top.i_axi_arid,
            $root.m_vlsit_axi2tlul_top.i_axi_araddr,
            $root.m_vlsit_axi2tlul_top.i_axi_arlen,
            $root.m_vlsit_axi2tlul_top.i_axi_arsize,
            $root.m_vlsit_axi2tlul_top.i_axi_arburst,
            $root.m_vlsit_axi2tlul_top.i_axi_arlock,
            $root.m_vlsit_axi2tlul_top.i_axi_arcache,
            $root.m_vlsit_axi2tlul_top.i_axi_arprot,
            $root.m_vlsit_axi2tlul_top.i_axi_arqos,
            $root.m_vlsit_axi2tlul_top.i_axi_arregion})));

// AXI4 channel response stability: VALID and all response payload fields hold
// while READY is low, unless reset aborts the transfer (REQ-IF-001).
as_axi_r_stable: assert property (@(posedge $root.m_vlsit_axi2tlul_top.i_clk_main)
    $root.m_vlsit_axi2tlul_top.i_rst_n_main &&
    $root.m_vlsit_axi2tlul_top.o_axi_rvalid &&
    !$root.m_vlsit_axi2tlul_top.i_axi_rready |=>
    !$root.m_vlsit_axi2tlul_top.i_rst_n_main ||
    ($root.m_vlsit_axi2tlul_top.o_axi_rvalid &&
     {$root.m_vlsit_axi2tlul_top.o_axi_rid,
      $root.m_vlsit_axi2tlul_top.o_axi_rdata,
      $root.m_vlsit_axi2tlul_top.o_axi_rresp,
      $root.m_vlsit_axi2tlul_top.o_axi_rlast} ==
     $past({$root.m_vlsit_axi2tlul_top.o_axi_rid,
            $root.m_vlsit_axi2tlul_top.o_axi_rdata,
            $root.m_vlsit_axi2tlul_top.o_axi_rresp,
            $root.m_vlsit_axi2tlul_top.o_axi_rlast})));

as_axi_b_stable: assert property (@(posedge $root.m_vlsit_axi2tlul_top.i_clk_main)
    $root.m_vlsit_axi2tlul_top.i_rst_n_main &&
    $root.m_vlsit_axi2tlul_top.o_axi_bvalid &&
    !$root.m_vlsit_axi2tlul_top.i_axi_bready |=>
    !$root.m_vlsit_axi2tlul_top.i_rst_n_main ||
    ($root.m_vlsit_axi2tlul_top.o_axi_bvalid &&
     {$root.m_vlsit_axi2tlul_top.o_axi_bid,
      $root.m_vlsit_axi2tlul_top.o_axi_bresp} ==
     $past({$root.m_vlsit_axi2tlul_top.o_axi_bid,
            $root.m_vlsit_axi2tlul_top.o_axi_bresp})));

// TL-UL A must hold VALID and every payload field under backpressure
// (REQ-IF-004). Split predicates keep each bit-vector expression <= 64 bits.
as_tl_a_valid_stable: assert property (@(posedge $root.m_vlsit_axi2tlul_top.i_clk_main)
    $root.m_vlsit_axi2tlul_top.i_rst_n_main &&
    $root.m_vlsit_axi2tlul_top.o_tl_a_valid &&
    !$root.m_vlsit_axi2tlul_top.i_tl_a_ready |=>
    !$root.m_vlsit_axi2tlul_top.i_rst_n_main ||
    $root.m_vlsit_axi2tlul_top.o_tl_a_valid);
as_tl_a_opcode_stable: assert property (@(posedge $root.m_vlsit_axi2tlul_top.i_clk_main)
    $root.m_vlsit_axi2tlul_top.i_rst_n_main && $root.m_vlsit_axi2tlul_top.o_tl_a_valid &&
    !$root.m_vlsit_axi2tlul_top.i_tl_a_ready |=>
    !$root.m_vlsit_axi2tlul_top.i_rst_n_main ||
    $root.m_vlsit_axi2tlul_top.o_tl_a_opcode == $past($root.m_vlsit_axi2tlul_top.o_tl_a_opcode));
as_tl_a_param_stable: assert property (@(posedge $root.m_vlsit_axi2tlul_top.i_clk_main)
    $root.m_vlsit_axi2tlul_top.i_rst_n_main && $root.m_vlsit_axi2tlul_top.o_tl_a_valid &&
    !$root.m_vlsit_axi2tlul_top.i_tl_a_ready |=>
    !$root.m_vlsit_axi2tlul_top.i_rst_n_main ||
    $root.m_vlsit_axi2tlul_top.o_tl_a_param == $past($root.m_vlsit_axi2tlul_top.o_tl_a_param));
as_tl_a_size_stable: assert property (@(posedge $root.m_vlsit_axi2tlul_top.i_clk_main)
    $root.m_vlsit_axi2tlul_top.i_rst_n_main && $root.m_vlsit_axi2tlul_top.o_tl_a_valid &&
    !$root.m_vlsit_axi2tlul_top.i_tl_a_ready |=>
    !$root.m_vlsit_axi2tlul_top.i_rst_n_main ||
    $root.m_vlsit_axi2tlul_top.o_tl_a_size == $past($root.m_vlsit_axi2tlul_top.o_tl_a_size));
as_tl_a_src_stable: assert property (@(posedge $root.m_vlsit_axi2tlul_top.i_clk_main)
    $root.m_vlsit_axi2tlul_top.i_rst_n_main && $root.m_vlsit_axi2tlul_top.o_tl_a_valid &&
    !$root.m_vlsit_axi2tlul_top.i_tl_a_ready |=>
    !$root.m_vlsit_axi2tlul_top.i_rst_n_main ||
    $root.m_vlsit_axi2tlul_top.o_tl_a_src == $past($root.m_vlsit_axi2tlul_top.o_tl_a_src));
as_tl_a_addr_stable: assert property (@(posedge $root.m_vlsit_axi2tlul_top.i_clk_main)
    $root.m_vlsit_axi2tlul_top.i_rst_n_main && $root.m_vlsit_axi2tlul_top.o_tl_a_valid &&
    !$root.m_vlsit_axi2tlul_top.i_tl_a_ready |=>
    !$root.m_vlsit_axi2tlul_top.i_rst_n_main ||
    $root.m_vlsit_axi2tlul_top.o_tl_a_addr == $past($root.m_vlsit_axi2tlul_top.o_tl_a_addr));
as_tl_a_mask_stable: assert property (@(posedge $root.m_vlsit_axi2tlul_top.i_clk_main)
    $root.m_vlsit_axi2tlul_top.i_rst_n_main && $root.m_vlsit_axi2tlul_top.o_tl_a_valid &&
    !$root.m_vlsit_axi2tlul_top.i_tl_a_ready |=>
    !$root.m_vlsit_axi2tlul_top.i_rst_n_main ||
    $root.m_vlsit_axi2tlul_top.o_tl_a_mask == $past($root.m_vlsit_axi2tlul_top.o_tl_a_mask));
as_tl_a_data_stable: assert property (@(posedge $root.m_vlsit_axi2tlul_top.i_clk_main)
    $root.m_vlsit_axi2tlul_top.i_rst_n_main && $root.m_vlsit_axi2tlul_top.o_tl_a_valid &&
    !$root.m_vlsit_axi2tlul_top.i_tl_a_ready |=>
    !$root.m_vlsit_axi2tlul_top.i_rst_n_main ||
    $root.m_vlsit_axi2tlul_top.o_tl_a_data == $past($root.m_vlsit_axi2tlul_top.o_tl_a_data));
as_tl_a_user_stable: assert property (@(posedge $root.m_vlsit_axi2tlul_top.i_clk_main)
    $root.m_vlsit_axi2tlul_top.i_rst_n_main && $root.m_vlsit_axi2tlul_top.o_tl_a_valid &&
    !$root.m_vlsit_axi2tlul_top.i_tl_a_ready |=>
    !$root.m_vlsit_axi2tlul_top.i_rst_n_main ||
    $root.m_vlsit_axi2tlul_top.o_tl_a_user == $past($root.m_vlsit_axi2tlul_top.o_tl_a_user));

// Specification-grounded channel encodings and TL-UL request contract.
as_axi_response_encoding: assert property (@(posedge $root.m_vlsit_axi2tlul_top.i_clk_main)
    $root.m_vlsit_axi2tlul_top.i_rst_n_main &&
    ((!$root.m_vlsit_axi2tlul_top.o_axi_rvalid ||
      $root.m_vlsit_axi2tlul_top.o_axi_rresp[0] == 1'b0) &&
     (!$root.m_vlsit_axi2tlul_top.o_axi_bvalid ||
      $root.m_vlsit_axi2tlul_top.o_axi_bresp[0] == 1'b0)));
as_tl_a_opcode_param: assert property (@(posedge $root.m_vlsit_axi2tlul_top.i_clk_main)
    $root.m_vlsit_axi2tlul_top.i_rst_n_main && $root.m_vlsit_axi2tlul_top.o_tl_a_valid |->
    (($root.m_vlsit_axi2tlul_top.o_tl_a_opcode == 3'h4 ||
      $root.m_vlsit_axi2tlul_top.o_tl_a_opcode == 3'h0 ||
      $root.m_vlsit_axi2tlul_top.o_tl_a_opcode == 3'h1) &&
     $root.m_vlsit_axi2tlul_top.o_tl_a_param == 3'h0));
as_tl_get_blanked_data: assert property (@(posedge $root.m_vlsit_axi2tlul_top.i_clk_main)
    $root.m_vlsit_axi2tlul_top.i_rst_n_main && $root.m_vlsit_axi2tlul_top.o_tl_a_valid &&
    $root.m_vlsit_axi2tlul_top.o_tl_a_opcode == 3'h4 |->
    $root.m_vlsit_axi2tlul_top.o_tl_a_data == 32'hFFFF_FFFF);
as_tl_user_encoding: assert property (@(posedge $root.m_vlsit_axi2tlul_top.i_clk_main)
    $root.m_vlsit_axi2tlul_top.i_rst_n_main && $root.m_vlsit_axi2tlul_top.o_tl_a_valid |->
    (($root.m_vlsit_axi2tlul_top.o_tl_a_user[17:14] == 4'h6 ||
      $root.m_vlsit_axi2tlul_top.o_tl_a_user[17:14] == 4'h9) &&
     $root.m_vlsit_axi2tlul_top.o_tl_a_user[13:7] == 7'h7F &&
     $root.m_vlsit_axi2tlul_top.o_tl_a_user[6:0] == 7'h7F));
as_tl_size_alignment: assert property (@(posedge $root.m_vlsit_axi2tlul_top.i_clk_main)
    $root.m_vlsit_axi2tlul_top.i_rst_n_main && $root.m_vlsit_axi2tlul_top.o_tl_a_valid |->
    ($root.m_vlsit_axi2tlul_top.o_tl_a_size <= 2 &&
     ($root.m_vlsit_axi2tlul_top.o_tl_a_size != 1 ||
      $root.m_vlsit_axi2tlul_top.o_tl_a_addr[0] == 1'b0) &&
     ($root.m_vlsit_axi2tlul_top.o_tl_a_size != 2 ||
      $root.m_vlsit_axi2tlul_top.o_tl_a_addr[1:0] == 2'b00)));
as_tl_get_mask: assert property (@(posedge $root.m_vlsit_axi2tlul_top.i_clk_main)
    $root.m_vlsit_axi2tlul_top.i_rst_n_main && $root.m_vlsit_axi2tlul_top.o_tl_a_valid &&
    $root.m_vlsit_axi2tlul_top.o_tl_a_opcode == 3'h4 |->
    (($root.m_vlsit_axi2tlul_top.o_tl_a_size == 0 &&
      (($root.m_vlsit_axi2tlul_top.o_tl_a_addr[1:0] == 0 && $root.m_vlsit_axi2tlul_top.o_tl_a_mask == 4'b0001) ||
       ($root.m_vlsit_axi2tlul_top.o_tl_a_addr[1:0] == 1 && $root.m_vlsit_axi2tlul_top.o_tl_a_mask == 4'b0010) ||
       ($root.m_vlsit_axi2tlul_top.o_tl_a_addr[1:0] == 2 && $root.m_vlsit_axi2tlul_top.o_tl_a_mask == 4'b0100) ||
       ($root.m_vlsit_axi2tlul_top.o_tl_a_addr[1:0] == 3 && $root.m_vlsit_axi2tlul_top.o_tl_a_mask == 4'b1000))) ||
     ($root.m_vlsit_axi2tlul_top.o_tl_a_size == 1 &&
      (($root.m_vlsit_axi2tlul_top.o_tl_a_addr[1:0] == 0 && $root.m_vlsit_axi2tlul_top.o_tl_a_mask == 4'b0011) ||
       ($root.m_vlsit_axi2tlul_top.o_tl_a_addr[1:0] == 2 && $root.m_vlsit_axi2tlul_top.o_tl_a_mask == 4'b1100))) ||
     ($root.m_vlsit_axi2tlul_top.o_tl_a_size == 2 &&
      $root.m_vlsit_axi2tlul_top.o_tl_a_mask == 4'b1111)));
as_tl_put_mask_opcode: assert property (@(posedge $root.m_vlsit_axi2tlul_top.i_clk_main)
    $root.m_vlsit_axi2tlul_top.i_rst_n_main && $root.m_vlsit_axi2tlul_top.o_tl_a_valid &&
    ($root.m_vlsit_axi2tlul_top.o_tl_a_opcode == 3'h0 ||
     $root.m_vlsit_axi2tlul_top.o_tl_a_opcode == 3'h1) |->
    (($root.m_vlsit_axi2tlul_top.o_tl_a_size == 0 &&
      (($root.m_vlsit_axi2tlul_top.o_tl_a_addr[1:0] == 0 &&
        ($root.m_vlsit_axi2tlul_top.o_tl_a_mask == 4'b0001 || $root.m_vlsit_axi2tlul_top.o_tl_a_mask == 0)) ||
       ($root.m_vlsit_axi2tlul_top.o_tl_a_addr[1:0] == 1 &&
        ($root.m_vlsit_axi2tlul_top.o_tl_a_mask == 4'b0010 || $root.m_vlsit_axi2tlul_top.o_tl_a_mask == 0)) ||
       ($root.m_vlsit_axi2tlul_top.o_tl_a_addr[1:0] == 2 &&
        ($root.m_vlsit_axi2tlul_top.o_tl_a_mask == 4'b0100 || $root.m_vlsit_axi2tlul_top.o_tl_a_mask == 0)) ||
       ($root.m_vlsit_axi2tlul_top.o_tl_a_addr[1:0] == 3 &&
        ($root.m_vlsit_axi2tlul_top.o_tl_a_mask == 4'b1000 || $root.m_vlsit_axi2tlul_top.o_tl_a_mask == 0)))) ||
     ($root.m_vlsit_axi2tlul_top.o_tl_a_size == 1 &&
      (($root.m_vlsit_axi2tlul_top.o_tl_a_addr[1:0] == 0 &&
        ($root.m_vlsit_axi2tlul_top.o_tl_a_mask[3:2] == 0)) ||
       ($root.m_vlsit_axi2tlul_top.o_tl_a_addr[1:0] == 2 &&
        ($root.m_vlsit_axi2tlul_top.o_tl_a_mask[1:0] == 0)))) ||
     ($root.m_vlsit_axi2tlul_top.o_tl_a_size == 2)) &&
    (($root.m_vlsit_axi2tlul_top.o_tl_a_opcode == 3'h0) ==
     (($root.m_vlsit_axi2tlul_top.o_tl_a_size == 0 &&
       (($root.m_vlsit_axi2tlul_top.o_tl_a_addr[1:0] == 0 && $root.m_vlsit_axi2tlul_top.o_tl_a_mask == 4'b0001) ||
        ($root.m_vlsit_axi2tlul_top.o_tl_a_addr[1:0] == 1 && $root.m_vlsit_axi2tlul_top.o_tl_a_mask == 4'b0010) ||
        ($root.m_vlsit_axi2tlul_top.o_tl_a_addr[1:0] == 2 && $root.m_vlsit_axi2tlul_top.o_tl_a_mask == 4'b0100) ||
        ($root.m_vlsit_axi2tlul_top.o_tl_a_addr[1:0] == 3 && $root.m_vlsit_axi2tlul_top.o_tl_a_mask == 4'b1000))) ||
      ($root.m_vlsit_axi2tlul_top.o_tl_a_size == 1 &&
       (($root.m_vlsit_axi2tlul_top.o_tl_a_addr[1:0] == 0 && $root.m_vlsit_axi2tlul_top.o_tl_a_mask == 4'b0011) ||
        ($root.m_vlsit_axi2tlul_top.o_tl_a_addr[1:0] == 2 && $root.m_vlsit_axi2tlul_top.o_tl_a_mask == 4'b1100))) ||
      ($root.m_vlsit_axi2tlul_top.o_tl_a_size == 2 && $root.m_vlsit_axi2tlul_top.o_tl_a_mask == 4'b1111))));
as_tl_tag_direction: assert property (@(posedge $root.m_vlsit_axi2tlul_top.i_clk_main)
    $root.m_vlsit_axi2tlul_top.i_rst_n_main && $root.m_vlsit_axi2tlul_top.o_tl_a_valid |->
    (($root.m_vlsit_axi2tlul_top.o_tl_a_opcode == 3'h4 &&
      $root.m_vlsit_axi2tlul_top.o_tl_a_src[2] == 1'b0) ||
     (($root.m_vlsit_axi2tlul_top.o_tl_a_opcode == 3'h0 ||
       $root.m_vlsit_axi2tlul_top.o_tl_a_opcode == 3'h1) &&
      $root.m_vlsit_axi2tlul_top.o_tl_a_src[2] == 1'b1)));

// Reset contract is sampled synchronously at the Q3AFORMAL clock. Asynchronous
// assertion timing is not claimed by this one-clock proof profile.
as_reset_clears_valids: assert property (@(posedge $root.m_vlsit_axi2tlul_top.i_clk_main)
    !$root.m_vlsit_axi2tlul_top.i_rst_n_main |=>
    (!$root.m_vlsit_axi2tlul_top.o_axi_rvalid &&
     !$root.m_vlsit_axi2tlul_top.o_axi_bvalid &&
     !$root.m_vlsit_axi2tlul_top.o_tl_a_valid &&
     !$root.m_vlsit_axi2tlul_top.o_evt_orphan_resp &&
     !$root.m_vlsit_axi2tlul_top.o_evt_bad_resp &&
     !$root.m_vlsit_axi2tlul_top.o_evt_axi_err_rd &&
     !$root.m_vlsit_axi2tlul_top.o_evt_axi_err_wr));
as_tl_d_ready_reset_low: assert property (@(posedge $root.m_vlsit_axi2tlul_top.i_clk_main)
    !$root.m_vlsit_axi2tlul_top.i_rst_n_main |=>
    !$root.m_vlsit_axi2tlul_top.o_tl_d_ready);
as_tl_d_ready_second_cycle: assert property (@(posedge $root.m_vlsit_axi2tlul_top.i_clk_main)
    !$root.m_vlsit_axi2tlul_top.i_rst_n_main ##1
    $root.m_vlsit_axi2tlul_top.i_rst_n_main |=>
    $root.m_vlsit_axi2tlul_top.o_tl_d_ready);
as_tl_d_ready_sticky: assert property (@(posedge $root.m_vlsit_axi2tlul_top.i_clk_main)
    $root.m_vlsit_axi2tlul_top.i_rst_n_main && $root.m_vlsit_axi2tlul_top.o_tl_d_ready |=>
    !$root.m_vlsit_axi2tlul_top.i_rst_n_main ||
    $root.m_vlsit_axi2tlul_top.o_tl_d_ready);

// Reachability goals are deliberately separate from proof claims.
c_axi_ar_accept: cover property (@(posedge $root.m_vlsit_axi2tlul_top.i_clk_main)
    $root.m_vlsit_axi2tlul_top.i_rst_n_main && $root.m_vlsit_axi2tlul_top.i_axi_arvalid &&
    $root.m_vlsit_axi2tlul_top.o_axi_arready);
c_axi_aw_accept: cover property (@(posedge $root.m_vlsit_axi2tlul_top.i_clk_main)
    $root.m_vlsit_axi2tlul_top.i_rst_n_main && $root.m_vlsit_axi2tlul_top.i_axi_awvalid &&
    $root.m_vlsit_axi2tlul_top.o_axi_awready);
c_axi_w_accept: cover property (@(posedge $root.m_vlsit_axi2tlul_top.i_clk_main)
    $root.m_vlsit_axi2tlul_top.i_rst_n_main && $root.m_vlsit_axi2tlul_top.i_axi_wvalid &&
    $root.m_vlsit_axi2tlul_top.o_axi_wready);
c_tl_a_get: cover property (@(posedge $root.m_vlsit_axi2tlul_top.i_clk_main)
    $root.m_vlsit_axi2tlul_top.i_rst_n_main && $root.m_vlsit_axi2tlul_top.o_tl_a_valid &&
    $root.m_vlsit_axi2tlul_top.o_tl_a_opcode == 3'h4 &&
    $root.m_vlsit_axi2tlul_top.i_tl_a_ready);
c_tl_a_put: cover property (@(posedge $root.m_vlsit_axi2tlul_top.i_clk_main)
    $root.m_vlsit_axi2tlul_top.i_rst_n_main && $root.m_vlsit_axi2tlul_top.o_tl_a_valid &&
    ($root.m_vlsit_axi2tlul_top.o_tl_a_opcode == 3'h0 ||
     $root.m_vlsit_axi2tlul_top.o_tl_a_opcode == 3'h1) &&
    $root.m_vlsit_axi2tlul_top.i_tl_a_ready);
c_tl_a_stall: cover property (@(posedge $root.m_vlsit_axi2tlul_top.i_clk_main)
    $root.m_vlsit_axi2tlul_top.i_rst_n_main && $root.m_vlsit_axi2tlul_top.o_tl_a_valid &&
    !$root.m_vlsit_axi2tlul_top.i_tl_a_ready ##1
    $root.m_vlsit_axi2tlul_top.o_tl_a_valid && $root.m_vlsit_axi2tlul_top.i_tl_a_ready);
c_axi_r_stall: cover property (@(posedge $root.m_vlsit_axi2tlul_top.i_clk_main)
    $root.m_vlsit_axi2tlul_top.i_rst_n_main && $root.m_vlsit_axi2tlul_top.o_axi_rvalid &&
    !$root.m_vlsit_axi2tlul_top.i_axi_rready ##1
    $root.m_vlsit_axi2tlul_top.o_axi_rvalid && $root.m_vlsit_axi2tlul_top.i_axi_rready);
c_axi_b_stall: cover property (@(posedge $root.m_vlsit_axi2tlul_top.i_clk_main)
    $root.m_vlsit_axi2tlul_top.i_rst_n_main && $root.m_vlsit_axi2tlul_top.o_axi_bvalid &&
    !$root.m_vlsit_axi2tlul_top.i_axi_bready ##1
    $root.m_vlsit_axi2tlul_top.o_axi_bvalid && $root.m_vlsit_axi2tlul_top.i_axi_bready);
c_reset_release: cover property (@(posedge $root.m_vlsit_axi2tlul_top.i_clk_main)
    !$root.m_vlsit_axi2tlul_top.i_rst_n_main ##1
    $root.m_vlsit_axi2tlul_top.i_rst_n_main ##1
    $root.m_vlsit_axi2tlul_top.o_tl_d_ready);
