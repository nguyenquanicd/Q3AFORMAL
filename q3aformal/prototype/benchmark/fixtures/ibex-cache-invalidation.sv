module ibex_cache_invalidation import ibex_pkg::*; (input logic clk_i, rst_ni);
  logic started_q, released_last_sample_q, reset_done_q;
  logic [1:0] key_age_q;
  logic [IC_INDEX_W:0] tag_writes_q;
  logic [IC_NUM_WAYS-1:0] tag_req, data_req;
  logic tag_write, cache_busy, data_write, cache_valid, instr_req;
  logic [IC_INDEX_W-1:0] tag_addr, data_addr;
  logic [IC_TAG_SIZE-1:0] tag_wdata, tag_rdata [IC_NUM_WAYS];
  logic [IC_LINE_SIZE-1:0] data_wdata, data_rdata [IC_NUM_WAYS];
  logic [31:0] cache_rdata, cache_addr, instr_addr;
  wire clear_write = tag_write && (&tag_req);
  wire key_available = key_age_q === 2'd2;

`ifdef Q3A_IBEX_CACHE_REFILL
  localparam logic [31:0] TargetAddress = 32'h80000100;
  localparam logic [IC_INDEX_W-1:0] TargetIndex = TargetAddress[IC_INDEX_HI:IC_LINE_W];
  localparam logic [31:0] FirstWord = 32'h00100193;
  localparam logic [31:0] SecondWord = 32'h00200213;
  logic [2:0] phase_q;
  logic bus_reply_q, hit_seen_q;
  logic [31:0] bus_word_q;
  wire fixture_branch = phase_q === 3'd1 || phase_q === 3'd3;
  wire fixture_ready = 1'b1;
  wire fixture_grant = (phase_q === 3'd1 || phase_q === 3'd2) && instr_req === 1'b1 &&
    instr_addr[31:IC_LINE_W] === TargetAddress[31:IC_LINE_W];
  wire target_fill = tag_write && tag_addr === TargetIndex &&
    tag_wdata[IC_TAG_SIZE-1] === 1'b1 && data_write && (|data_req);
  wire lookup_hit = dut.lookup_valid_ic1 && dut.tag_hit_ic1;
  always_ff @(posedge clk_i or negedge rst_ni) begin
    if (!rst_ni) begin
      phase_q <= 3'd0;
      bus_reply_q <= 1'b0;
      bus_word_q <= 32'b0;
      hit_seen_q <= 1'b0;
    end else begin
      case (phase_q)
        3'd0: if (tag_writes_q === {1'b1, {IC_INDEX_W{1'b0}}} && cache_busy === 1'b0)
          phase_q <= 3'd1;
        3'd1: phase_q <= 3'd2;
        3'd2: if (target_fill) phase_q <= 3'd3;
        3'd3: phase_q <= 3'd4;
        default: ;
      endcase
      bus_reply_q <= fixture_grant;
      if (fixture_grant)
        bus_word_q <= instr_addr[BUS_W] ? SecondWord : FirstWord;
      if (phase_q === 3'd4) hit_seen_q <= hit_seen_q || lookup_hit;
    end
  end

  for (genvar way = 0; way < IC_NUM_WAYS; way++) begin : ram_model
    logic [IC_TAG_SIZE-1:0] stored_tag_q;
    logic [IC_LINE_SIZE-1:0] stored_data_q;
    always_ff @(posedge clk_i or negedge rst_ni) begin
      if (!rst_ni) begin
        stored_tag_q <= '0;
        stored_data_q <= '0;
        tag_rdata[way] <= '0;
        data_rdata[way] <= '0;
      end else begin
        if (tag_req[way]) begin
          if (tag_write) begin
            if (tag_addr === TargetIndex) stored_tag_q <= tag_wdata;
          end else
            tag_rdata[way] <= (tag_addr === TargetIndex) ? stored_tag_q : '0;
        end
        if (data_req[way]) begin
          if (data_write) begin
            if (data_addr === TargetIndex) stored_data_q <= data_wdata;
          end else
            data_rdata[way] <= (data_addr === TargetIndex) ? stored_data_q : '0;
        end
      end
    end
  end
`else
  localparam logic [31:0] TargetAddress = 32'b0;
  wire fixture_branch = 1'b0;
  wire fixture_ready = 1'b0;
  wire fixture_grant = 1'b0;
  wire bus_reply_q = 1'b0;
  wire [31:0] bus_word_q = 32'b0;
  for (genvar way = 0; way < IC_NUM_WAYS; way++) begin : ram_stub
    assign tag_rdata[way] = {IC_TAG_SIZE{1'b0}};
    assign data_rdata[way] = {IC_LINE_SIZE{1'b0}};
  end
`endif

  ibex_icache dut (
    .clk_i(clk_i), .rst_ni(rst_ni), .req_i(fixture_branch), .branch_i(fixture_branch), .addr_i(TargetAddress),
    .ready_i(fixture_ready), .valid_o(cache_valid), .rdata_o(cache_rdata), .addr_o(cache_addr), .err_o(), .err_plus2_o(),
    .instr_req_o(instr_req), .instr_gnt_i(fixture_grant), .instr_addr_o(instr_addr), .instr_rdata_i(bus_word_q),
    .instr_err_i(1'b0), .instr_rvalid_i(bus_reply_q),
    .ic_tag_req_o(tag_req), .ic_tag_write_o(tag_write), .ic_tag_addr_o(tag_addr),
    .ic_tag_wdata_o(tag_wdata), .ic_tag_rdata_i(tag_rdata),
    .ic_data_req_o(data_req), .ic_data_write_o(data_write), .ic_data_addr_o(data_addr),
    .ic_data_wdata_o(data_wdata), .ic_data_rdata_i(data_rdata),
    .ic_scr_key_valid_i(key_available), .ic_scr_key_req_o(),
    .icache_enable_i(1'b1), .icache_inval_i(1'b0), .busy_o(cache_busy), .ecc_error_o()
  );

  always_ff @(posedge clk_i) begin
    started_q <= 1'b1;
    released_last_sample_q <= rst_ni;
  end

  always_ff @(posedge clk_i or negedge rst_ni) begin
    if (!rst_ni) begin
      reset_done_q <= 1'b0;
      key_age_q <= 2'd0;
      tag_writes_q <= '0;
    end else begin
      reset_done_q <= 1'b1;
      if (key_age_q < 2'd2) key_age_q <= key_age_q + 2'd1;
      if (clear_write) tag_writes_q <= tag_writes_q + {{IC_INDEX_W{1'b0}}, 1'b1};
    end
  end

  Startup_M: assume property (@(posedge clk_i) rst_ni === (started_q === 1'b1));
  StableReset_M: assume property (@(posedge clk_i)
    released_last_sample_q !== 1'b1 || reset_done_q === 1'b1);
  p_cache_clear_order: assert property (@(posedge clk_i)
    rst_ni && clear_write |-> tag_addr === tag_writes_q[IC_INDEX_W-1:0]
    && !tag_writes_q[IC_INDEX_W] && tag_wdata[IC_TAG_SIZE-1] === 1'b0
    && data_req === {IC_NUM_WAYS{1'b0}});
  c_cache_full_invalidation: cover property (@(posedge clk_i)
    rst_ni && tag_writes_q === {1'b1, {IC_INDEX_W{1'b0}}} && cache_busy === 1'b0);
`ifdef Q3A_IBEX_CACHE_REFILL
  c_cache_refill_then_hit: cover property (@(posedge clk_i)
    (rst_ni && phase_q === 3'd4 && (lookup_hit || hit_seen_q === 1'b1) && cache_valid
      && cache_addr === TargetAddress && cache_rdata === FirstWord
      && fixture_grant === 1'b0 && bus_reply_q === 1'b0)
    ##1 (rst_ni && cache_valid && cache_addr === TargetAddress + 32'd4
      && cache_rdata === SecondWord && fixture_grant === 1'b0 && bus_reply_q === 1'b0));
`endif
endmodule
