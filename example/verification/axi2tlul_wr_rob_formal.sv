// Verification wrapper for the original reorder buffer. It monitors two ID contexts.
module axi2tlul_wr_rob_formal #(
  parameter logic [31:0] PARA_NUM_WR = 16,
  parameter logic [31:0] PARA_NUM_ID_WR = 4,
  parameter logic [31:0] PARA_AXI_ID_W = 8,
  localparam logic [31:0] LPARA_IDX_W = $clog2(PARA_NUM_WR),
  localparam logic [31:0] LPARA_CNT_W = $clog2(PARA_NUM_WR) + 1,
  localparam logic [31:0] LPARA_CTX_W = (PARA_NUM_ID_WR > 1) ? $clog2(PARA_NUM_ID_WR) : 1
) (
  input  wire                      i_clk_main,
  input  wire                      i_rst_n_main,

  input  wire                      i_alloc_en,
  input  wire                      i_alloc_gen,
  input  wire  [PARA_AXI_ID_W-1:0] i_alloc_id,
  input  wire                      i_alloc_last,
  input  wire                      i_pin_valid,
  input  wire  [PARA_AXI_ID_W-1:0] i_pin_id,
  output logic                     o_alloc_ok,
  output logic [LPARA_IDX_W-1:0]   o_alloc_slot,

  input  wire                      i_cmp_valid,
  input  wire  [LPARA_IDX_W-1:0]   i_cmp_idx,
  input  wire                      i_cmp_err,
  output logic                     o_cmp_orphan,

  output logic                     o_axi_bvalid,
  input  wire                      i_axi_bready,
  output logic [PARA_AXI_ID_W-1:0] o_axi_bid,
  output logic [1:0]               o_axi_bresp
);

    m_vlsit_axi2tlul_wr_rob #(
        .PARA_NUM_WR(PARA_NUM_WR),
        .PARA_NUM_ID_WR(PARA_NUM_ID_WR),
        .PARA_AXI_ID_W(PARA_AXI_ID_W)
    ) dut (
        .i_clk_main(i_clk_main),
        .i_rst_n_main(i_rst_n_main),
        .i_alloc_en(i_alloc_en),
        .i_alloc_gen(i_alloc_gen),
        .i_alloc_id(i_alloc_id),
        .i_alloc_last(i_alloc_last),
        .i_pin_valid(i_pin_valid),
        .i_pin_id(i_pin_id),
        .o_alloc_ok(o_alloc_ok),
        .o_alloc_slot(o_alloc_slot),
        .i_cmp_valid(i_cmp_valid),
        .i_cmp_idx(i_cmp_idx),
        .i_cmp_err(i_cmp_err),
        .o_cmp_orphan(o_cmp_orphan),
        .o_axi_bvalid(o_axi_bvalid),
        .i_axi_bready(i_axi_bready),
        .o_axi_bid(o_axi_bid),
        .o_axi_bresp(o_axi_bresp)
    );

    // Recount the actual RTL bitmap instead of using its stored counter.
    logic [PARA_NUM_WR-1:0] busy;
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
        for (int i = 0; i < PARA_NUM_WR; i = i + 1)
            if (!busy[i]) free_slots = free_slots + 1'b1;
    end

    as_rob_free_count: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
        rtl_free == free_slots);
    as_rob_context_ids_unique: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
        !(&context_live) || id0 != id1);
    as_rob_allocation_eligibility: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
        o_alloc_ok == (context_available && (free_slots != 0)));
    as_rob_no_busy_slot_allocation: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
        i_alloc_en && o_alloc_ok |-> !busy[o_alloc_slot]);
    // Transition lemmas for the free-count invariant. Keep the retirement
    // and count hypotheses visible so they can be checked separately.
    logic [PARA_NUM_WR-1:0] busy_next, pending;
    logic [LPARA_CNT_W-1:0] free_next;
    logic retire, retire_busy;
    assign busy_next = dut.w_busy_nxt;
    assign pending = dut.reg_pend;
    assign retire = dut.w_retire;
    assign retire_busy = busy[dut.w_ret_slot];

    always_comb begin
        free_next = '0;
        for (int i = 0; i < PARA_NUM_WR; i = i + 1)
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
        !i_rst_n_main |=> busy == '0 && rtl_free == LPARA_CNT_W'(PARA_NUM_WR));
    c_rob_retire_and_allocate: cover property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
        retire && retire_busy && i_alloc_en && o_alloc_ok && !busy[o_alloc_slot] &&
        rtl_free == free_slots && dut.w_free_cnt_nxt == free_next);
    // Follow each live context from its head through its tail. Stale link
    // values after the tail are intentionally outside the check.
    logic [1:0][LPARA_IDX_W-1:0] context_head, context_tail;
    logic [1:0] context_empty, queue_ok;
    logic [1:0][PARA_NUM_WR-1:0] queue_slots;
    logic [1:0][PARA_NUM_WR-1:0][LPARA_IDX_W-1:0] queue_rank;
    logic [PARA_NUM_WR-1:0][LPARA_IDX_W-1:0] successor;
    logic [LPARA_IDX_W-1:0] retirement_slot;
    assign context_head[0] = dut.reg_ctx_head[0];
    assign context_head[1] = dut.reg_ctx_head[1];
    assign context_tail[0] = dut.reg_ctx_tail[0];
    assign context_tail[1] = dut.reg_ctx_tail[1];
    assign context_empty = dut.reg_ctx_empty;
    assign retirement_slot = dut.w_ret_slot;

    for (genvar slot = 0; slot < PARA_NUM_WR; slot = slot + 1) begin : g_successor
        assign successor[slot] = dut.reg_nxt_slot[slot];
    end
    for (genvar ctx = 0; ctx < 2; ctx = ctx + 1) begin : g_queue_walk
        logic reached_tail, walk_valid;
        logic [LPARA_IDX_W-1:0] cursor;
        logic [PARA_NUM_WR-1:0] visited;
        always_comb begin
            reached_tail = !context_live[ctx] || context_empty[ctx];
            walk_valid = 1'b1;
            visited = '0;
            queue_rank[ctx] = '0;
            cursor = context_head[ctx];
            for (int step = 0; step < PARA_NUM_WR; step = step + 1) begin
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
    logic [1:0][PARA_NUM_WR-1:0] next_queue_slots;
    logic [PARA_NUM_WR-1:0][LPARA_IDX_W-1:0] next_successor;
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
    for (genvar slot = 0; slot < PARA_NUM_WR; slot = slot + 1) begin : g_next_successor
        assign next_successor[slot] = link_enable && link_index == slot ?
                                     link_target : successor[slot];
    end
    for (genvar ctx = 0; ctx < 2; ctx = ctx + 1) begin : g_next_walk
        logic reached_tail, walk_valid;
        logic [LPARA_IDX_W-1:0] cursor;
        logic [PARA_NUM_WR-1:0] visited;
        always_comb begin
            reached_tail = !next_live[ctx] || next_empty[ctx];
            walk_valid = 1'b1;
            visited = '0;
            cursor = next_head[ctx];
            for (int step = 0; step < PARA_NUM_WR; step = step + 1) begin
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
    logic [PARA_NUM_WR-1:0][PARA_AXI_ID_W-1:0] reference_id;
    logic [PARA_NUM_WR-1:0][PARA_NUM_WR-1:0] reference_older, queue_older;
    logic [PARA_NUM_WR-1:0] reference_ids_match, reference_last, completed_slots;
    assign completed_slots = dut.reg_done;
    logic reordered_pair, same_id_order_invariant;
    axi2tlul_slot_order_monitor #(
        .SLOT_COUNT(PARA_NUM_WR), .ID_WIDTH(PARA_AXI_ID_W)
    ) u_slot_order (
        .clk(i_clk_main), .rst_n(i_rst_n_main),
        .allocate(i_alloc_en && o_alloc_ok), .allocation_slot(o_alloc_slot), .allocation_id(i_alloc_id),
        .allocation_last(i_alloc_last), .retire(retire), .retirement_slot(retirement_slot),
        .busy(busy), .pending(pending), .done(completed_slots),
        .complete(i_cmp_valid), .completion_slot(i_cmp_idx),
        .allocated_id(reference_id), .allocated_last(reference_last), .older_before(reference_older),
        .reversed_pair_retiring_in_order(reordered_pair)
    );
    for (genvar slot = 0; slot < PARA_NUM_WR; slot = slot + 1) begin : g_order_slot
        assign reference_ids_match[slot] = !busy[slot] ||
            (dut.reg_slot_id[slot] == reference_id[slot] && dut.reg_last[slot] == reference_last[slot] &&
             (!queue_slots[0][slot] || id0 == reference_id[slot]) &&
             (!queue_slots[1][slot] || id1 == reference_id[slot]));
        for (genvar older = 0; older < PARA_NUM_WR; older = older + 1) begin : g_order_pair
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

    // A B response identifies the last retired slot of its burst.
    logic reference_bvalid;
    logic [PARA_AXI_ID_W-1:0] reference_bid;
    wire reference_b_arrival;
    logic same_id_output_invariant;
    assign reference_b_arrival = retire && reference_last[retirement_slot];
    always_ff @(posedge i_clk_main or negedge i_rst_n_main) begin
        if (!i_rst_n_main) begin
            reference_bvalid <= 1'b0;
            reference_bid <= '0;
        end else begin
            reference_bvalid <= reference_b_arrival || (reference_bvalid && !i_axi_bready);
            if (reference_b_arrival) reference_bid <= reference_id[retirement_slot];
        end
    end
    assign same_id_output_invariant = same_id_order_invariant &&
        o_axi_bvalid == reference_bvalid && (!reference_bvalid || o_axi_bid == reference_bid);
    as_rob_axi_id_follows_allocated_slot: assert property (@(posedge i_clk_main) disable iff (!i_rst_n_main)
        o_axi_bvalid == reference_bvalid && (!reference_bvalid || o_axi_bid == reference_bid));

`ifdef Q3A_VERIFY_WRITE_ERROR
    // Capture a completion's error by slot before considering response
    // order. Accumulate errors only as beats retire in their context.
    logic [PARA_NUM_WR-1:0] write_completion_seen, write_completion_error, write_slot_error_ok;
    for (genvar slot = 0; slot < PARA_NUM_WR; slot = slot + 1) begin : g_completed_write
        always_ff @(posedge i_clk_main or negedge i_rst_n_main) begin
            if (!i_rst_n_main) begin
                write_completion_seen[slot] <= 1'b0;
                write_completion_error[slot] <= 1'b0;
            end else if (i_alloc_en && o_alloc_ok && o_alloc_slot == slot) begin
                write_completion_seen[slot] <= i_alloc_gen;
                write_completion_error[slot] <= i_alloc_gen;
            end else if (i_cmp_valid && pending[slot] && i_cmp_idx == slot) begin
                write_completion_seen[slot] <= 1'b1;
                write_completion_error[slot] <= i_cmp_err;
            end
        end
        assign write_slot_error_ok[slot] = !busy[slot] ||
            (completed_slots[slot] == write_completion_seen[slot] &&
             (!write_completion_seen[slot] || dut.reg_err[slot] == write_completion_error[slot]));
    end

    logic [1:0] write_burst_error;
    logic expected_b_error, write_error_order_invariant;
    wire [1:0] retiring_context;
    wire retiring_error, accumulated_error;
    assign retiring_context = {queue_slots[1][retirement_slot], queue_slots[0][retirement_slot]};
    assign retiring_error = dut.w_bypass ? i_cmp_err : write_completion_error[retirement_slot];
    assign accumulated_error = retiring_error || (|(retiring_context & write_burst_error));
    for (genvar ctx = 0; ctx < 2; ctx = ctx + 1) begin : g_context_error_ref
        always_ff @(posedge i_clk_main or negedge i_rst_n_main) begin
            if (!i_rst_n_main) write_burst_error[ctx] <= 1'b0;
            else if (!context_live[ctx]) write_burst_error[ctx] <= 1'b0;
            else if (retire && retiring_context[ctx])
                write_burst_error[ctx] <= !reference_last[retirement_slot] && accumulated_error;
        end
    end
    always_ff @(posedge i_clk_main or negedge i_rst_n_main) begin
        if (!i_rst_n_main) expected_b_error <= 1'b0;
        else if (reference_b_arrival) expected_b_error <= accumulated_error;
    end
    assign write_error_order_invariant = same_id_output_invariant && (&write_slot_error_ok) &&
        ((write_burst_error ^ dut.reg_ctx_err) & context_live) == '0 &&
        (!reference_bvalid || o_axi_bresp == {expected_b_error, 1'b0});
    as_rob_write_retires_only_completed_slots: assert property (@(posedge i_clk_main)
        disable iff (!i_rst_n_main)
        retire |-> (write_completion_seen[retirement_slot] ||
            (dut.w_bypass && i_cmp_valid && pending[retirement_slot] && i_cmp_idx == retirement_slot)));
    as_rob_write_final_waits_for_b_capacity: assert property (@(posedge i_clk_main)
        disable iff (!i_rst_n_main)
        reference_b_arrival |-> !o_axi_bvalid || i_axi_bready);
    as_rob_write_b_next_occupancy_exact: assert property (@(posedge i_clk_main)
        disable iff (!i_rst_n_main)
        dut.w_bvalid_nxt == (reference_b_arrival || (o_axi_bvalid && !i_axi_bready)));
    as_rob_write_status_follows_retired_burst: assert property (@(posedge i_clk_main)
        disable iff (!i_rst_n_main)
        (&write_slot_error_ok) && (!reference_bvalid || o_axi_bresp == {expected_b_error, 1'b0}));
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
