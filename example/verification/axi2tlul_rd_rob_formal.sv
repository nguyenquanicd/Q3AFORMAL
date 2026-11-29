// Verification wrapper for the original reorder buffer. It monitors two ID contexts.
module axi2tlul_rd_rob_formal #(
  parameter logic [31:0] PARA_NUM_RD = 16,
  parameter logic [31:0] PARA_NUM_ID_RD = 4,
  parameter logic [31:0] PARA_AXI_ID_W = 8,
  parameter logic [31:0] PARA_DATA_W = 32,
  localparam logic [31:0] LPARA_IDX_W = $clog2(PARA_NUM_RD),
  localparam logic [31:0] LPARA_CNT_W = $clog2(PARA_NUM_RD) + 1,
  localparam logic [31:0] LPARA_CTX_W = (PARA_NUM_ID_RD > 1) ? $clog2(PARA_NUM_ID_RD) : 1
) (
  input  wire                      i_clk_main,
  input  wire                      i_rst_n_main,

  input  wire                      i_alloc_en,
  input  wire                      i_alloc_gen,
  input  wire  [PARA_AXI_ID_W-1:0] i_alloc_id,
  input  wire                      i_alloc_last,
  input  wire  [LPARA_CNT_W-1:0]   i_alloc_need,
  input  wire                      i_pin_valid,
  input  wire  [PARA_AXI_ID_W-1:0] i_pin_id,
  output logic                     o_alloc_ok,
  output logic [LPARA_IDX_W-1:0]   o_alloc_slot,

  input  wire                      i_cmp_valid,
  input  wire  [LPARA_IDX_W-1:0]   i_cmp_idx,
  input  wire                      i_cmp_err,
  input  wire  [PARA_DATA_W-1:0]   i_cmp_data,
  output logic                     o_cmp_orphan,

  output logic                     o_store_wr_en,
  output logic [LPARA_IDX_W-1:0]   o_store_wr_addr,
  output logic [PARA_DATA_W-1:0]   o_store_wr_data,
  output logic                     o_store_rd_en,
  output logic [LPARA_IDX_W-1:0]   o_store_rd_addr,
  input  wire  [PARA_DATA_W-1:0]   i_store_rd_data,

  output logic                     o_axi_rvalid,
  input  wire                      i_axi_rready,
  output logic [PARA_AXI_ID_W-1:0] o_axi_rid,
  output logic [PARA_DATA_W-1:0]   o_axi_rdata,
  output logic [1:0]               o_axi_rresp,
  output logic                     o_axi_rlast
);

    logic [PARA_DATA_W-1:0] storage_read_word;
`ifdef Q3A_VERIFY_READ_STORAGE
    m_vlsit_axi2tlul_store #(
        .PARA_DEPTH(PARA_NUM_RD), .PARA_DATA_W(PARA_DATA_W), .PARA_STORE_MACRO(0)
    ) u_storage (
        .i_clk_main(i_clk_main), .i_wr_en(o_store_wr_en), .i_wr_addr(o_store_wr_addr),
        .i_wr_data(o_store_wr_data), .i_rd_en(o_store_rd_en), .i_rd_addr(o_store_rd_addr),
        .o_rd_data(storage_read_word)
    );
`else
    assign storage_read_word = i_store_rd_data;
`endif

    m_vlsit_axi2tlul_rd_rob #(
        .PARA_NUM_RD(PARA_NUM_RD),
        .PARA_NUM_ID_RD(PARA_NUM_ID_RD),
        .PARA_AXI_ID_W(PARA_AXI_ID_W),
        .PARA_DATA_W(PARA_DATA_W)
    ) dut (
        .i_clk_main(i_clk_main),
        .i_rst_n_main(i_rst_n_main),
        .i_alloc_en(i_alloc_en),
        .i_alloc_gen(i_alloc_gen),
        .i_alloc_id(i_alloc_id),
        .i_alloc_last(i_alloc_last),
        .i_alloc_need(i_alloc_need),
        .i_pin_valid(i_pin_valid),
        .i_pin_id(i_pin_id),
        .o_alloc_ok(o_alloc_ok),
        .o_alloc_slot(o_alloc_slot),
        .i_cmp_valid(i_cmp_valid),
        .i_cmp_idx(i_cmp_idx),
        .i_cmp_err(i_cmp_err),
        .i_cmp_data(i_cmp_data),
        .o_cmp_orphan(o_cmp_orphan),
        .o_store_wr_en(o_store_wr_en),
        .o_store_wr_addr(o_store_wr_addr),
        .o_store_wr_data(o_store_wr_data),
        .o_store_rd_en(o_store_rd_en),
        .o_store_rd_addr(o_store_rd_addr),
        .i_store_rd_data(storage_read_word),
        .o_axi_rvalid(o_axi_rvalid),
        .i_axi_rready(i_axi_rready),
        .o_axi_rid(o_axi_rid),
        .o_axi_rdata(o_axi_rdata),
        .o_axi_rresp(o_axi_rresp),
        .o_axi_rlast(o_axi_rlast)
    );

    // Recount the actual RTL bitmap instead of using its stored counter.
    logic [PARA_NUM_RD-1:0] busy;
    logic [LPARA_CNT_W-1:0] free_slots, rtl_free;
    logic [1:0] context_live;
    logic [PARA_AXI_ID_W-1:0] id0, id1;
    logic context_available;

    assign busy = dut.reg_busy;
    assign rtl_free = dut.reg_free_cnt;
    assign context_live = dut.reg_ctx_valid;
    assign id0 = dut.reg_ctx_id[0];
    assign id1 = dut.reg_ctx_id[1];
    assign context_available = !(&context_live) || i_alloc_id == id0 || i_alloc_id == id1;

    always_comb begin
        free_slots = '0;
        for (int i = 0; i < PARA_NUM_RD; i = i + 1)
            if (!busy[i]) free_slots = free_slots + 1'b1;
    end

`ifdef Q3A_READ_DEMAND_CONTRACT
    // Paired with as_integrated_rd_need_range on the complete bridge.
    am_rob_read_demand_range: assume property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
        i_alloc_need >= 1 && i_alloc_need <= PARA_NUM_RD);
`endif
    as_rob_free_count: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
        rtl_free == free_slots);
    as_rob_context_ids_unique: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
        !(&context_live) || id0 != id1);
    as_rob_allocation_eligibility: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
        o_alloc_ok == (context_available && (free_slots >= i_alloc_need)));
    as_rob_no_busy_slot_allocation: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
        i_alloc_en && o_alloc_ok |-> !busy[o_alloc_slot]);
    // Transition lemmas for the free-count invariant. Keep the retirement
    // and count hypotheses visible so they can be checked separately.
    logic [PARA_NUM_RD-1:0] busy_next, pending;
    logic [LPARA_CNT_W-1:0] free_next;
    logic retire, retire_busy;
    assign busy_next = dut.w_busy_nxt;
    assign pending = dut.reg_pend;
    assign retire = dut.w_retire;
    assign retire_busy = busy[dut.w_ret_slot];

    always_comb begin
        free_next = '0;
        for (int i = 0; i < PARA_NUM_RD; i = i + 1)
            if (!busy_next[i]) free_next = free_next + 1'b1;
    end

    as_rob_pending_is_busy: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
        (pending & ~busy) == '0);
    as_rob_retirement_has_busy_slot: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
        retire |-> retire_busy);
    as_rob_selects_free_bitmap_slot: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
        !(&busy) |-> !busy[o_alloc_slot]);
    as_rob_count_step: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
        rtl_free == free_slots && (!retire || retire_busy) |->
        dut.w_free_cnt_nxt == free_next);
    as_rob_reset_count_bitmap: assert property (@(posedge i_clk_main)
        !i_rst_n_main |=> busy == '0 && rtl_free == LPARA_CNT_W'(PARA_NUM_RD));
    c_rob_retire_and_allocate: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
        retire && retire_busy && i_alloc_en && o_alloc_ok && !busy[o_alloc_slot] &&
        rtl_free == free_slots && dut.w_free_cnt_nxt == free_next);
    // Follow each live context from its head through its tail. Stale link
    // values after the tail are intentionally outside the check.
    logic [1:0][LPARA_IDX_W-1:0] context_head, context_tail;
    logic [1:0] context_empty, queue_ok;
    logic [1:0][PARA_NUM_RD-1:0] queue_slots;
    logic [1:0][PARA_NUM_RD-1:0][LPARA_IDX_W-1:0] queue_rank;
    logic [PARA_NUM_RD-1:0][LPARA_IDX_W-1:0] successor;
    logic [LPARA_IDX_W-1:0] retirement_slot;
    assign context_head[0] = dut.reg_ctx_head[0];
    assign context_head[1] = dut.reg_ctx_head[1];
    assign context_tail[0] = dut.reg_ctx_tail[0];
    assign context_tail[1] = dut.reg_ctx_tail[1];
    assign context_empty = dut.reg_ctx_empty;
    assign retirement_slot = dut.w_ret_slot;

    for (genvar slot = 0; slot < PARA_NUM_RD; slot = slot + 1) begin : g_successor
        assign successor[slot] = dut.reg_nxt_slot[slot];
    end
    for (genvar ctx = 0; ctx < 2; ctx = ctx + 1) begin : g_queue_walk
        logic reached_tail, walk_valid;
        logic [LPARA_IDX_W-1:0] cursor;
        logic [PARA_NUM_RD-1:0] visited;
        always_comb begin
            reached_tail = !context_live[ctx] || context_empty[ctx];
            walk_valid = 1'b1;
            visited = '0;
            queue_rank[ctx] = '0;
            cursor = context_head[ctx];
            for (int step = 0; step < PARA_NUM_RD; step = step + 1) begin
                if (!reached_tail) begin
                    if (!busy[cursor] || visited[cursor]) walk_valid = 1'b0;
                    visited[cursor] = 1'b1;
                    queue_rank[ctx][cursor] = LPARA_IDX_W'(step);
                    if (cursor == context_tail[ctx]) reached_tail = 1'b1;
                    else cursor = successor[cursor];
                end
            end
        end
        assign queue_ok[ctx] = walk_valid && reached_tail;
        assign queue_slots[ctx] = visited;
    end

    logic [1:0][LPARA_IDX_W-1:0] next_head, next_tail;
    logic [1:0] next_live, next_empty, next_queue_ok;
    logic [1:0][PARA_NUM_RD-1:0] next_queue_slots;
    logic [PARA_NUM_RD-1:0][LPARA_IDX_W-1:0] next_successor;
    logic next_partition, current_partition;
    logic [LPARA_IDX_W-1:0] link_index, link_target;
    logic link_enable;
    assign next_head[0] = dut.w_ctx_head_nxt[0];
    assign next_head[1] = dut.w_ctx_head_nxt[1];
    assign next_tail[0] = dut.w_ctx_tail_nxt[0];
    assign next_tail[1] = dut.w_ctx_tail_nxt[1];
    assign next_live = dut.w_ctx_valid_nxt;
    assign next_empty = dut.w_ctx_empty_nxt;
    assign link_enable = dut.w_link_en;
    assign link_index = dut.w_link_idx;
    assign link_target = dut.w_free_slot;
    for (genvar slot = 0; slot < PARA_NUM_RD; slot = slot + 1) begin : g_next_successor
        assign next_successor[slot] = link_enable && link_index == slot ?
                                     link_target : successor[slot];
    end
    for (genvar ctx = 0; ctx < 2; ctx = ctx + 1) begin : g_next_walk
        logic reached_tail, walk_valid;
        logic [LPARA_IDX_W-1:0] cursor;
        logic [PARA_NUM_RD-1:0] visited;
        always_comb begin
            reached_tail = !next_live[ctx] || next_empty[ctx];
            walk_valid = 1'b1;
            visited = '0;
            cursor = next_head[ctx];
            for (int step = 0; step < PARA_NUM_RD; step = step + 1) begin
                if (!reached_tail) begin
                    if (!busy_next[cursor] || visited[cursor]) walk_valid = 1'b0;
                    visited[cursor] = 1'b1;
                    if (cursor == next_tail[ctx]) reached_tail = 1'b1;
                    else cursor = next_successor[cursor];
                end
            end
        end
        assign next_queue_ok[ctx] = walk_valid && reached_tail;
        assign next_queue_slots[ctx] = visited;
    end

    assign current_partition = (&queue_ok) && (queue_slots[0] & queue_slots[1]) == '0 &&
                               (queue_slots[0] | queue_slots[1]) == busy;
    assign next_partition = (&next_queue_ok) && (next_queue_slots[0] & next_queue_slots[1]) == '0 &&
                            (next_queue_slots[0] | next_queue_slots[1]) == busy_next;

    as_rob_queue_partition_reset: assert property (@(posedge i_clk_main)
        !i_rst_n_main |=> current_partition && busy == '0 && context_live == '0);
    as_rob_queue_partition_step: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
        current_partition && rtl_free == free_slots && (!(&context_live) || id0 != id1)
        |-> next_partition);
    logic [LPARA_CNT_W-1:0] next_rtl_free;
    assign next_rtl_free = dut.w_free_cnt_nxt;

    logic joint_capacity_ok;
    assign joint_capacity_ok = current_partition && rtl_free == free_slots &&
                               (!(&context_live) || id0 != id1);
    logic pending_partition_ok;
    assign pending_partition_ok = joint_capacity_ok && (pending & ~busy) == '0 &&
                                  (pending & dut.reg_done) == '0;
    // Reconcile the AXI lock before buffered beats with the scheduler lock
    // after them. The AXI output comes before the prefetch entry.
    logic r_burst_active, after_output_active, after_prefetch_active;
    logic [PARA_AXI_ID_W-1:0] r_burst_id, after_output_id, after_prefetch_id;
    logic [PARA_NUM_RD-1:0] slot_owner_matches;
    logic r_pipeline_lock_ok;
    always_ff @(posedge i_clk_main or negedge i_rst_n_main) begin
        if (!i_rst_n_main) begin
            r_burst_active <= 1'b0;
            r_burst_id <= '0;
        end else if (o_axi_rvalid && i_axi_rready) begin
            if (!r_burst_active) r_burst_id <= o_axi_rid;
            r_burst_active <= !o_axi_rlast;
        end
    end
    assign after_output_active = o_axi_rvalid ? !o_axi_rlast : r_burst_active;
    assign after_output_id = o_axi_rvalid ? o_axi_rid : r_burst_id;
    assign after_prefetch_active = dut.reg_pf_valid ? !dut.reg_pf_last : after_output_active;
    assign after_prefetch_id = dut.reg_pf_valid ? dut.reg_pf_id : after_output_id;
    for (genvar slot = 0; slot < PARA_NUM_RD; slot = slot + 1) begin : g_slot_owner
        assign slot_owner_matches[slot] =
            (!queue_slots[0][slot] || dut.reg_slot_id[slot] == id0) &&
            (!queue_slots[1][slot] || dut.reg_slot_id[slot] == id1);
    end
    assign r_pipeline_lock_ok = pending_partition_ok && (&slot_owner_matches) &&
        (!r_burst_active || !o_axi_rvalid || o_axi_rid == r_burst_id) &&
        (!after_output_active || !dut.reg_pf_valid || dut.reg_pf_id == after_output_id) &&
        (after_prefetch_active == dut.reg_r_active) &&
        (!after_prefetch_active || after_prefetch_id == dut.reg_r_id);
    as_rob_r_burst_id_locked: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
        r_burst_active && o_axi_rvalid |-> o_axi_rid == r_burst_id);
    as_rob_live_slot_id_ownership: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
        (&slot_owner_matches));

    // Check that a matching context survives every cycle in which its
    // pin is asserted, even if the cycle retires the last queued slot.
    logic [1:0] held_pinned_context;
    logic [PARA_AXI_ID_W-1:0] held_pin_id;
    logic pinned_context_preserved, pinned_context_invariant;
    always_ff @(posedge i_clk_main or negedge i_rst_n_main) begin
        if (!i_rst_n_main) begin
            held_pinned_context <= '0;
            held_pin_id <= '0;
        end else begin
            held_pinned_context[0] <= i_pin_valid && context_live[0] && id0 == i_pin_id;
            held_pinned_context[1] <= i_pin_valid && context_live[1] && id1 == i_pin_id;
            held_pin_id <= i_pin_id;
        end
    end
    assign pinned_context_preserved =
        (!held_pinned_context[0] || (context_live[0] && id0 == held_pin_id)) &&
        (!held_pinned_context[1] || (context_live[1] && id1 == held_pin_id));
    assign pinned_context_invariant = pending_partition_ok && pinned_context_preserved;
    as_rob_pinned_context_preserved: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
        pinned_context_preserved);

    logic [PARA_NUM_RD-1:0][PARA_AXI_ID_W-1:0] reference_id;
    logic [PARA_NUM_RD-1:0][PARA_NUM_RD-1:0] reference_older, queue_older;
    logic [PARA_NUM_RD-1:0] reference_ids_match, reference_last, completed_slots;
    assign completed_slots = dut.reg_done;
    logic reordered_pair, same_id_order_invariant;
    axi2tlul_slot_order_monitor #(
        .SLOT_COUNT(PARA_NUM_RD), .ID_WIDTH(PARA_AXI_ID_W)
    ) u_slot_order (
        .clk(i_clk_main), .rst_n(i_rst_n_main),
        .allocate(i_alloc_en && o_alloc_ok), .allocation_slot(o_alloc_slot), .allocation_id(i_alloc_id),
        .allocation_last(i_alloc_last), .retire(retire), .retirement_slot(retirement_slot),
        .busy(busy), .pending(pending), .done(completed_slots),
        .complete(i_cmp_valid), .completion_slot(i_cmp_idx),
        .allocated_id(reference_id), .allocated_last(reference_last), .older_before(reference_older),
        .reversed_pair_retiring_in_order(reordered_pair)
    );
    for (genvar slot = 0; slot < PARA_NUM_RD; slot = slot + 1) begin : g_order_slot
        assign reference_ids_match[slot] = !busy[slot] ||
            (dut.reg_slot_id[slot] == reference_id[slot] && dut.reg_last[slot] == reference_last[slot] &&
             (!queue_slots[0][slot] || id0 == reference_id[slot]) &&
             (!queue_slots[1][slot] || id1 == reference_id[slot]));
        for (genvar older = 0; older < PARA_NUM_RD; older = older + 1) begin : g_order_pair
            assign queue_older[slot][older] =
                (queue_slots[0][slot] && queue_slots[0][older] && queue_rank[0][older] < queue_rank[0][slot]) ||
                (queue_slots[1][slot] && queue_slots[1][older] && queue_rank[1][older] < queue_rank[1][slot]);
        end
    end
    assign same_id_order_invariant = pending_partition_ok && (&reference_ids_match) &&
                                    reference_older == queue_older;
    as_rob_same_id_retirement_order: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
        retire |-> reference_older[retirement_slot] == '0);
    as_rob_same_id_queue_matches_accept_order: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
        reference_older == queue_older && (&reference_ids_match));
    c_rob_later_completion_waits_for_older: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
        reordered_pair);

    // Advance the reference metadata only on an actual retirement or on
    // transfer out of the prefetch stage. No internal ID/LAST feeds it.
    logic reference_pf_valid, reference_rvalid, reference_pf_last, reference_rlast;
    logic [PARA_AXI_ID_W-1:0] reference_pf_id, reference_rid;
    wire reference_r_free, reference_prefetch_move, reference_bypass;
    logic same_id_output_invariant;
    assign reference_r_free = !reference_rvalid || i_axi_rready;
    assign reference_prefetch_move = reference_pf_valid && reference_r_free;
    assign reference_bypass = retire && dut.w_bypass;
    always_ff @(posedge i_clk_main or negedge i_rst_n_main) begin
        if (!i_rst_n_main) begin
            reference_pf_valid <= 1'b0;
            reference_pf_last <= 1'b0;
            reference_pf_id <= '0;
            reference_rvalid <= 1'b0;
            reference_rlast <= 1'b0;
            reference_rid <= '0;
        end else begin
            reference_pf_valid <= (retire && !reference_bypass) ||
                                  (reference_pf_valid && !reference_prefetch_move);
            if (retire && !reference_bypass) begin
                reference_pf_id <= reference_id[retirement_slot];
                reference_pf_last <= reference_last[retirement_slot];
            end
            reference_rvalid <= (reference_rvalid && !i_axi_rready) ||
                                reference_bypass || reference_prefetch_move;
            if (reference_bypass) begin
                reference_rid <= reference_id[retirement_slot];
                reference_rlast <= reference_last[retirement_slot];
            end else if (reference_prefetch_move) begin
                reference_rid <= reference_pf_id;
                reference_rlast <= reference_pf_last;
            end
        end
    end
    assign same_id_output_invariant = same_id_order_invariant &&
        reference_pf_valid == dut.reg_pf_valid &&
        (!reference_pf_valid || {reference_pf_id, reference_pf_last} == {dut.reg_pf_id, dut.reg_pf_last}) &&
        o_axi_rvalid == reference_rvalid &&
        (!reference_rvalid || {o_axi_rid, o_axi_rlast} == {reference_rid, reference_rlast});
    as_rob_axi_id_follows_allocated_slot: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
        o_axi_rvalid == reference_rvalid &&
        (!reference_rvalid || {o_axi_rid, o_axi_rlast} == {reference_rid, reference_rlast}));

`ifdef Q3A_VERIFY_READ_STORAGE
    // Independently record each accepted completion according to its slot.
    // A live completed beat remains comparable until it is retired.
    logic [PARA_NUM_RD-1:0][PARA_DATA_W-1:0] read_completion_payload;
    logic [PARA_NUM_RD-1:0] read_completion_error, read_completion_seen, read_completion_synthetic;
    logic [PARA_NUM_RD-1:0] retained_completion_ok;
    for (genvar slot = 0; slot < PARA_NUM_RD; slot = slot + 1) begin : g_retained_read
        always_ff @(posedge i_clk_main or negedge i_rst_n_main) begin
            if (!i_rst_n_main) begin
                read_completion_payload[slot] <= '0;
                read_completion_error[slot] <= 1'b0;
                read_completion_seen[slot] <= 1'b0;
                read_completion_synthetic[slot] <= 1'b0;
            end else if (i_alloc_en && o_alloc_ok && o_alloc_slot == slot) begin
                read_completion_error[slot] <= i_alloc_gen;
                read_completion_seen[slot] <= i_alloc_gen;
                read_completion_synthetic[slot] <= i_alloc_gen;
            end else if (i_cmp_valid && pending[slot] && i_cmp_idx == slot) begin
                read_completion_payload[slot] <= i_cmp_data;
                read_completion_error[slot] <= i_cmp_err;
                read_completion_seen[slot] <= 1'b1;
            end
        end
        assign retained_completion_ok[slot] = !busy[slot] ||
            (completed_slots[slot] == read_completion_seen[slot] &&
             dut.reg_gen[slot] == read_completion_synthetic[slot] &&
             (!read_completion_synthetic[slot] ||
              (read_completion_seen[slot] && read_completion_error[slot])) &&
             (!read_completion_seen[slot] ||
              (dut.reg_err[slot] == read_completion_error[slot] &&
               (read_completion_synthetic[slot] ||
                u_storage.gen_array.reg_mem[slot] == read_completion_payload[slot]))));
    end

    logic [PARA_DATA_W-1:0] expected_prefetch_data, expected_return_data;
    logic expected_prefetch_error, expected_return_error;
    logic read_data_invariant;
    always_ff @(posedge i_clk_main or negedge i_rst_n_main) begin
        if (!i_rst_n_main) begin
            expected_prefetch_data <= '0;
            expected_return_data <= '0;
            expected_prefetch_error <= 1'b0;
            expected_return_error <= 1'b0;
        end else begin
            if (retire && !reference_bypass) begin
                expected_prefetch_error <= read_completion_error[retirement_slot];
                expected_prefetch_data <= read_completion_error[retirement_slot] ||
                    read_completion_synthetic[retirement_slot] ? '0 : read_completion_payload[retirement_slot];
            end
            if (reference_bypass) begin
                expected_return_error <= i_cmp_err;
                expected_return_data <= i_cmp_err ? '0 : i_cmp_data;
            end else if (reference_prefetch_move) begin
                expected_return_error <= expected_prefetch_error;
                expected_return_data <= expected_prefetch_data;
            end
        end
    end
    assign read_data_invariant = same_id_output_invariant && (&retained_completion_ok) &&
        (!reference_pf_valid || (dut.reg_pf_err == expected_prefetch_error &&
         expected_prefetch_data == (dut.reg_pf_gen || dut.reg_pf_err ? '0 : storage_read_word))) &&
        (!reference_rvalid || (o_axi_rdata == expected_return_data &&
                               o_axi_rresp == {expected_return_error, 1'b0}));
    as_rob_read_data_survives_out_of_order_completion: assert property (@(posedge i_clk_main)
        disable iff (!i_rst_n_main)
        (&retained_completion_ok) &&
        (!reference_rvalid || (o_axi_rdata == expected_return_data &&
                               o_axi_rresp == {expected_return_error, 1'b0})));
`endif

    // Guarantees exported to the integrated tag lifecycle proof.
    as_rob_tag_allocator_contract: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
        (pending & ~busy) == '0 && rtl_free == free_slots &&
        (!(i_alloc_en && o_alloc_ok) || !busy[o_alloc_slot]));

    as_rob_joint_capacity_invariant: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
        joint_capacity_ok);
    as_rob_queue_view_commits: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
        1'b1 |=> {context_head, context_tail, context_live, context_empty, successor, busy, rtl_free} ==
                 $past({next_head, next_tail, next_live, next_empty, next_successor, busy_next, next_rtl_free}));
    c_rob_queue_step_link_and_retire: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
        current_partition && next_partition && link_enable && retire);

    as_rob_retirement_selects_live_head: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
        retire |-> ((context_live[0] && !context_empty[0] && retirement_slot == context_head[0]) ||
                    (context_live[1] && !context_empty[1] && retirement_slot == context_head[1])));
    as_rob_queue_partition: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
        current_partition && (pending & ~busy) == '0);
    c_rob_two_live_queues: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
        (|queue_slots[0]) && (|queue_slots[1]) && (&queue_ok) &&
        (context_head[0] != context_tail[0] || context_head[1] != context_tail[1]));
    c_rob_contexts_full: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
        (&context_live) && id0 != id1);
    c_rob_slots_full: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
        (&busy) && rtl_free == 0);
endmodule
