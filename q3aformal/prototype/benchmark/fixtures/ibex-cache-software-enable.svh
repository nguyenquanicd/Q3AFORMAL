// Include inside the Secure Ibex harness with ICache enabled and ECC disabled.
localparam logic [31:0] CacheTestAddress = 32'h80000100;
localparam logic [IC_INDEX_W-1:0] CacheTestIndex =
  CacheTestAddress[IC_INDEX_HI:IC_LINE_W];
logic cache_replay_started_q, cache_replay_released_q, cache_replay_reset_done_q;
logic [IC_INDEX_W:0] cache_clear_count_q;
logic [1:0] cache_target_grants_q;
logic cache_reply_q, cache_fill_seen_q, cache_hit_seen_q;
logic [31:0] cache_reply_word_q;
logic [TagSizeECC-1:0] cache_tag_read [IC_NUM_WAYS];
logic [LineSizeECC-1:0] cache_data_read [IC_NUM_WAYS];
wire cache_reset_complete = cache_clear_count_q === {1'b1, {IC_INDEX_W{1'b0}}};
wire cache_hit = dut.if_stage_i.gen_icache.icache_i.lookup_valid_ic1 &&
  dut.if_stage_i.gen_icache.icache_i.tag_hit_ic1;
wire cache_target_request =
  instr_addr_o[31:IC_LINE_W] === CacheTestAddress[31:IC_LINE_W];
wire cache_request_grant = rst_ni && cache_reset_complete && instr_req_o === 1'b1 &&
  (!cache_target_request || cache_target_grants_q < 2'd2);
wire [IbexMuBiWidth-1:0] cache_fetch_enable =
  cache_reset_complete ? IbexMuBiOn : IbexMuBiOff;

always_ff @(posedge clk_i) begin
  cache_replay_started_q <= 1'b1;
  cache_replay_released_q <= rst_ni;
end

always_ff @(posedge clk_i or negedge rst_ni) begin
  if (!rst_ni) begin
    cache_replay_reset_done_q <= 1'b0;
    cache_clear_count_q <= '0;
    cache_target_grants_q <= '0;
    cache_reply_q <= 1'b0;
    cache_reply_word_q <= '0;
    cache_fill_seen_q <= 1'b0;
    cache_hit_seen_q <= 1'b0;
  end else begin
    cache_replay_reset_done_q <= 1'b1;
    if (!cache_reset_complete && ic_tag_write_o && (&ic_tag_req_o) &&
        ic_tag_wdata_o[IC_TAG_SIZE-1] === 1'b0)
      cache_clear_count_q <= cache_clear_count_q + {{IC_INDEX_W{1'b0}}, 1'b1};
    cache_reply_q <= cache_request_grant;
    if (cache_request_grant) begin
      if (cache_target_request) cache_target_grants_q <= cache_target_grants_q + 2'd1;
      case (instr_addr_o)
`ifdef Q3A_IBEX_SKIP_CACHE_ENABLE
        32'h80000080: cache_reply_word_q <= 32'h00000013; // NOP
`else
        32'h80000080: cache_reply_word_q <= 32'h7c00d073; // CSRRWI x0, CPUCTRLSTS, 1
`endif
`ifdef Q3A_IBEX_CACHE_DELAY_FIRST_JUMP
        // Allow the CSR write to enable the cache before a predicted target fetch.
        32'h8000008c: cache_reply_word_q <= 32'h0740006f; // JAL x0, +116
`else
        32'h80000084: cache_reply_word_q <= 32'h07c0006f; // JAL x0, +124
`endif
        32'h80000100: cache_reply_word_q <= 32'h00100193; // ADDI x3, x0, 1
        32'h80000118: cache_reply_word_q <= 32'hfe9ff06f; // JAL x0, -24
        default:      cache_reply_word_q <= 32'h00000013; // NOP
      endcase
    end
    if (ic_tag_write_o && ic_tag_addr_o === CacheTestIndex &&
        ic_tag_wdata_o[IC_TAG_SIZE-1] === 1'b1 && ic_data_write_o && (|ic_data_req_o))
      cache_fill_seen_q <= 1'b1;
    if (cache_fill_seen_q && cache_hit) cache_hit_seen_q <= 1'b1;
  end
end

for (genvar way = 0; way < IC_NUM_WAYS; way++) begin : core_cache_ram
  logic [TagSizeECC-1:0] stored_tag_q;
  logic [LineSizeECC-1:0] stored_data_q;
  always_ff @(posedge clk_i or negedge rst_ni) begin
    if (!rst_ni) begin
      stored_tag_q <= '0;
      stored_data_q <= '0;
      cache_tag_read[way] <= '0;
      cache_data_read[way] <= '0;
    end else begin
      if (ic_tag_req_o[way]) begin
        if (ic_tag_write_o) begin
          if (ic_tag_addr_o === CacheTestIndex) stored_tag_q <= ic_tag_wdata_o;
        end else
          cache_tag_read[way] <= (ic_tag_addr_o === CacheTestIndex) ? stored_tag_q : '0;
      end
      if (ic_data_req_o[way]) begin
        if (ic_data_write_o) begin
          if (ic_data_addr_o === CacheTestIndex) stored_data_q <= ic_data_wdata_o;
        end else
          cache_data_read[way] <= (ic_data_addr_o === CacheTestIndex) ? stored_data_q : '0;
      end
    end
  end
end

CacheReplayStartup_M: assume property (@(posedge clk_i) rst_ni === (cache_replay_started_q === 1'b1));
CacheReplayStableReset_M: assume property (@(posedge clk_i)
  cache_replay_released_q !== 1'b1 || cache_replay_reset_done_q === 1'b1);
c_core_software_enabled_cache_hit: cover property (@(posedge clk_i)
  rst_ni && cache_reset_complete && dut.icache_enable && cache_hit_seen_q
  && cache_target_grants_q === 2'd2 && cache_reply_q === 1'b0
  && (WritebackStage ? dut.pc_wb : dut.pc_id) === CacheTestAddress
  && rf_we_wb_o && rf_waddr_wb_o === 5'd3
  && rf_wdata_wb_ecc_o === 32'd1);
