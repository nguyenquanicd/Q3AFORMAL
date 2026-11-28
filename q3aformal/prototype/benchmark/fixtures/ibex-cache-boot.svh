// Include with the directed C.ADDI fixture in the ICache-enabled core harness.
logic [1:0] cache_key_age_q;
always_ff @(posedge clk_i or negedge rst_ni) begin
  if (!rst_ni)
    cache_key_age_q <= 2'd0;
  else if (cache_key_age_q < 2'd2)
    cache_key_age_q <= cache_key_age_q + 2'd1;
end

CacheKey_M: assume property (@(posedge clk_i)
  ic_scr_key_valid_i === (cache_key_age_q === 2'd2));
for (genvar way = 0; way < IC_NUM_WAYS; way++) begin : cache_boot_ways
  CacheRam_M: assume property (@(posedge clk_i)
    ic_tag_rdata_i[way] === {TagSizeECC{1'b0}}
    && ic_data_rdata_i[way] === {LineSizeECC{1'b0}});
end

wire cache_tag_invalidation = dut.if_stage_i.gen_icache.icache_i.inval_write_req;
wire cache_activity_blocked = dut.if_stage_i.gen_icache.icache_i.inval_block_cache;
wire cache_lookup_accepted = dut.if_stage_i.gen_icache.icache_i.lookup_actual_ic0;

p_cache_invalidation_write: assert property (@(posedge clk_i)
  rst_ni && cache_tag_invalidation
  |-> ic_tag_write_o === 1'b1 && (&ic_tag_req_o) === 1'b1
  && ic_tag_wdata_o[IC_TAG_SIZE-1] === 1'b0 && cache_lookup_accepted === 1'b0);
c_cache_key_then_tag_clear: cover property (@(posedge clk_i)
  (rst_ni && ic_scr_key_req_o && !ic_scr_key_valid_i)
  ##[1:4] (cache_tag_invalidation && ic_tag_addr_o === {IC_INDEX_W{1'b0}})
  ##1 (cache_tag_invalidation && ic_tag_addr_o === {{(IC_INDEX_W-1){1'b0}}, 1'b1}));
c_cache_boot_bypass_writeback: cover property (@(posedge clk_i)
  rst_ni && cache_activity_blocked && !dut.icache_enable && dut.instr_is_compressed_id
  && rf_we_wb_o && rf_waddr_wb_o === 5'd3 && rf_wdata_wb_ecc_o === 32'h80000101);
