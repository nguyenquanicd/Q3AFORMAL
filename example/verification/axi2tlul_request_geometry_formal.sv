// Native request generators with symbolic slice traffic and grants.
// Reference geometry is calculated from the accepted start address and beat ordinal.
module axi2tlul_request_geometry_formal #(
    parameter int ADDR_W = 32,
    parameter int DATA_W = 32,
    parameter int ID_W = 1,
    parameter int SLOTS = 4,
    localparam int LANES = DATA_W / 8,
    localparam int BYTE_W = $clog2(LANES),
    localparam int SIZE_W = $clog2(BYTE_W + 1),
    localparam int AX_W = ID_W + ADDR_W + 14,
    localparam int W_W = DATA_W + LANES + 1,
    localparam int COUNT_W = $clog2(SLOTS) + 1
) (
    input logic clk, rst_n,
    input logic ax_valid,
    input logic [AX_W-1:0] ax_payload,
    input logic w_valid,
    input logic [W_W-1:0] w_payload,
    input logic allocation_ok, grant,
    output logic ax_ready, w_ready, request_valid, allocate, synthetic, allocated_last,
    output logic [ADDR_W-1:0] request_address,
    output logic [SIZE_W-1:0] request_size,
    output logic [LANES-1:0] request_mask,
    output logic [2:0] request_opcode
);
    logic request_instruction, pin_valid, error_event;
    logic [ID_W-1:0] allocated_id, pin_id;
    logic [COUNT_W-1:0] allocation_need;
    logic [DATA_W-1:0] request_data;
    logic implementation_idle, implementation_continuing, implementation_discarding;
`ifdef Q3A_GEOM_WRITE
    localparam bit WRITE_PATH = 1'b1;
    m_vlsit_axi2tlul_wr_req #(.PARA_ADDR_W(ADDR_W), .PARA_DATA_W(DATA_W), .PARA_AXI_ID_W(ID_W))
    dut (
        .i_clk_main(clk), .i_rst_n_main(rst_n),
        .i_aw_valid(ax_valid), .o_aw_ready(ax_ready), .i_aw_data(ax_payload),
        .i_w_valid(w_valid), .o_w_ready(w_ready), .i_w_data(w_payload),
        .o_req_valid(request_valid), .i_req_gnt(grant),
        .o_req_opcode(request_opcode), .o_req_addr(request_address), .o_req_size(request_size),
        .o_req_mask(request_mask), .o_req_data(request_data), .o_req_instr(request_instruction),
        .o_alloc_en(allocate), .o_alloc_gen(synthetic), .o_alloc_id(allocated_id),
        .o_alloc_last(allocated_last), .i_alloc_ok(allocation_ok), .o_pin_valid(pin_valid),
        .o_pin_id(pin_id), .o_evt_axi_err(error_event)
    );
    assign allocation_need = '0;
    assign implementation_idle = dut.reg_fsm_wr_current_state == 2'b00;
    assign implementation_continuing = dut.reg_fsm_wr_current_state == 2'b01;
    assign implementation_discarding = dut.reg_fsm_wr_current_state == 2'b10;
`else
    localparam bit WRITE_PATH = 1'b0;
    m_vlsit_axi2tlul_rd_req #(.PARA_ADDR_W(ADDR_W), .PARA_DATA_W(DATA_W),
                             .PARA_AXI_ID_W(ID_W), .PARA_NUM_RD(SLOTS))
    dut (
        .i_clk_main(clk), .i_rst_n_main(rst_n),
        .i_ar_valid(ax_valid), .o_ar_ready(ax_ready), .i_ar_data(ax_payload),
        .o_req_valid(request_valid), .i_req_gnt(grant), .o_req_addr(request_address),
        .o_req_size(request_size), .o_req_mask(request_mask), .o_req_instr(request_instruction),
        .o_alloc_en(allocate), .o_alloc_gen(synthetic), .o_alloc_id(allocated_id),
        .o_alloc_last(allocated_last), .o_alloc_need(allocation_need), .i_alloc_ok(allocation_ok),
        .o_pin_valid(pin_valid), .o_pin_id(pin_id), .o_evt_axi_err(error_event)
    );
    assign w_ready = 1'b0;
    assign request_opcode = 3'h4;
    assign request_data = '0;
    assign implementation_idle = dut.reg_fsm_rd_current_state == 2'b00;
    assign implementation_continuing = dut.reg_fsm_rd_current_state == 2'b01;
    assign implementation_discarding = dut.reg_fsm_rd_current_state == 2'b10;
`endif

    as_legal_grant: assume property (@(posedge clk) disable iff (!rst_n)
        grant |-> request_valid);

    wire [ADDR_W-1:0] head_address;
    wire [7:0] head_len;
    wire [2:0] head_size;
    wire [1:0] head_kind;
    assign head_address = ax_payload[ID_W +: ADDR_W];
    assign head_len = ax_payload[ID_W+ADDR_W +: 8];
    assign head_size = ax_payload[ID_W+ADDR_W+8 +: 3];
    assign head_kind = ax_payload[ID_W+ADDR_W+11 +: 2];

    logic continuing;
    logic [ADDR_W-1:0] saved_address;
    logic [7:0] saved_len, ordinal;
    logic [2:0] saved_size;
    logic [1:0] saved_kind;
    wire issued;
    assign issued = allocate && !synthetic;
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            continuing <= 1'b0;
            saved_address <= '0;
            saved_len <= '0;
            saved_size <= '0;
            saved_kind <= '0;
            ordinal <= '0;
        end else if (issued) begin
            if (!continuing) begin
                saved_address <= head_address;
                saved_len <= head_len;
                saved_size <= head_size;
                saved_kind <= head_kind;
                ordinal <= 8'd1;
                continuing <= head_len != 0;
            end else begin
                ordinal <= ordinal + 8'd1;
                continuing <= ordinal != saved_len;
            end
        end
    end

    wire [ADDR_W-1:0] origin, beat_bytes, container_mask, base_aligned, span_offset, raw_address;
    wire [7:0] burst_len, beat_index;
    wire [2:0] burst_size;
    wire [1:0] burst_kind;
    assign origin = continuing ? saved_address : head_address;
    assign burst_len = continuing ? saved_len : head_len;
    assign burst_size = continuing ? saved_size : head_size;
    assign burst_kind = continuing ? saved_kind : head_kind;
    assign beat_index = continuing ? ordinal : 8'd0;
    assign beat_bytes = ADDR_W'(1) << burst_size;
    assign container_mask = ((ADDR_W'(burst_len) + ADDR_W'(1)) << burst_size) - ADDR_W'(1);
    assign base_aligned = (origin >> burst_size) << burst_size;
    assign span_offset = ADDR_W'(beat_index) << burst_size;
    assign raw_address = beat_index == 0 || burst_kind == 0 ? origin :
        burst_kind == 2 ? (origin & ~container_mask) +
                          (((origin & container_mask) + span_offset) & container_mask) :
                          base_aligned + span_offset;

    wire [ADDR_W-1:0] aligned_address;
    wire [BYTE_W:0] first_lane, aligned_lane, one_past_lane;
    wire [LANES-1:0] valid_lanes, aligned_region, expected_mask;
    assign aligned_address = (raw_address >> burst_size) << burst_size;
    assign first_lane = {1'b0, raw_address[BYTE_W-1:0]};
    assign aligned_lane = {1'b0, aligned_address[BYTE_W-1:0]};
    assign one_past_lane = aligned_lane + (BYTE_W+1)'(beat_bytes);
    for (genvar lane = 0; lane < LANES; lane = lane + 1) begin : g_ref_lane
        assign valid_lanes[lane] = lane >= first_lane && lane < one_past_lane;
        assign aligned_region[lane] = lane >= aligned_lane && lane < one_past_lane;
    end
    assign expected_mask = WRITE_PATH ? valid_lanes & w_payload[DATA_W +: LANES] : valid_lanes;

    wire accepted_wrap_len, tracked_shape_legal, request_geometry_ok, burst_geometry_invariant;
    assign accepted_wrap_len = saved_len == 1 || saved_len == 3 || saved_len == 7 || saved_len == 15;
    assign tracked_shape_legal = saved_size <= BYTE_W && saved_kind != 3 &&
        (saved_kind != 2 || (accepted_wrap_len && (origin & (beat_bytes - ADDR_W'(1))) == '0)) &&
        (saved_kind != 0 || saved_len <= 15);
    assign burst_geometry_invariant = continuing == implementation_continuing &&
        (!continuing || (tracked_shape_legal && ordinal != 0 && ordinal <= saved_len &&
          dut.reg_addr == raw_address && dut.reg_left == saved_len - ordinal &&
          dut.reg_size == saved_size && dut.reg_burst == saved_kind && dut.reg_len == saved_len));
    assign request_geometry_ok = !request_valid ||
        (request_address == aligned_address && request_size == burst_size &&
         request_mask == expected_mask && allocated_last == (beat_index == burst_len) &&
         (!WRITE_PATH || (request_opcode == (expected_mask == aligned_region ? 3'h0 : 3'h1) &&
                          request_data == w_payload[DATA_W-1:0])));
    as_every_granted_beat_matches_geometry: assert property (@(posedge clk) disable iff (!rst_n)
        request_geometry_ok && (!issued || continuing || (ax_valid && ax_ready)) &&
        (!issued || !WRITE_PATH || (w_valid && w_ready)));
    // Independent legality check using the number of transfers that fit
    // before the end of the first aligned address's 4 KiB page.
    wire [16:0] head_page_offset, room_bytes, requested_beats;
    wire input_wrap_length_ok, reference_illegal, input_legality_agrees;
    assign head_page_offset = (17'(head_address[11:0]) >> head_size) << head_size;
    assign room_bytes = 17'd4096 - head_page_offset;
    assign requested_beats = 17'(head_len) + 17'd1;
    assign input_wrap_length_ok = head_len == 1 || head_len == 3 || head_len == 7 || head_len == 15;
    assign reference_illegal = head_size > BYTE_W || head_kind == 3 ||
        (head_kind == 0 && requested_beats > 17'd16) ||
        (head_kind == 1 && requested_beats > (room_bytes >> head_size)) ||
        (head_kind == 2 && (!input_wrap_length_ok || ((head_address >> head_size) << head_size) != head_address));
    assign input_legality_agrees = dut.w_illegal == reference_illegal;
    as_head_legality_matches_specification: assert property (@(posedge clk) disable iff (!rst_n)
        input_legality_agrees);
    as_invalid_head_consumed_without_tl_request: assert property (@(posedge clk) disable iff (!rst_n)
        implementation_idle && ax_valid && reference_illegal |->
           ax_ready && error_event && !request_valid && !allocate);

    logic discarding;
    logic [7:0] remaining_after_current;
    wire discarded_beat;
    wire illegal_burst_count_invariant;
    assign discarded_beat = discarding && (WRITE_PATH ? (w_valid && w_ready) : allocate);
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            discarding <= 1'b0;
            remaining_after_current <= '0;
        end else if (!continuing && !discarding && ax_valid && ax_ready && reference_illegal) begin
            discarding <= 1'b1;
            remaining_after_current <= head_len;
        end else if (discarded_beat) begin
            remaining_after_current <= remaining_after_current - 8'd1;
            if (remaining_after_current == 0) discarding <= 1'b0;
        end
    end
    assign illegal_burst_count_invariant = input_legality_agrees &&
        continuing == implementation_continuing && discarding == implementation_discarding &&
        (!continuing || (ordinal != 0 && ordinal <= saved_len && dut.reg_left == saved_len - ordinal)) &&
        (!discarding || dut.reg_left == remaining_after_current);
    as_discarded_burst_counts_and_synthetic_end: assert property (@(posedge clk) disable iff (!rst_n)
        discarding |-> synthetic && !request_valid &&
            (!allocate || (allocated_last == (remaining_after_current == 0))) &&
            (!WRITE_PATH || (allocate == (discarded_beat && remaining_after_current == 0))));
    // Offer every eligible beat and consume an input address exactly
    // once, including the no-request rejection path.
    wire expected_request;
    assign expected_request = allocation_ok && (!WRITE_PATH || w_valid) &&
        (continuing || (implementation_idle && ax_valid && !reference_illegal));
    as_each_eligible_beat_is_offered_and_consumed: assert property (@(posedge clk) disable iff (!rst_n)
        request_valid == expected_request && issued == (grant && expected_request) &&
        ax_ready == (implementation_idle && ((ax_valid && reference_illegal) || issued)) &&
        (!WRITE_PATH || discarding || w_ready == issued));
    c_fixed_seventeen_rejected: cover property (@(posedge clk) disable iff (!rst_n)
        implementation_idle && ax_valid && ax_ready && head_kind == 0 && head_len == 16 &&
        head_size <= BYTE_W && error_event && !request_valid);

`ifdef Q3A_WLAST_MITER
    // Compare two copies on the same slice stream with opposite WLAST.
    // Registers storing inactive metadata can differ before their first load.
    wire [W_W-1:0] opposite_wlast_payload;
    assign opposite_wlast_payload = {~w_payload[W_W-1], w_payload[W_W-2:0]};
    logic twin_ax_ready, twin_w_ready, twin_request_valid, twin_allocate, twin_synthetic, twin_last;
    logic twin_instr, twin_pin_valid, twin_error;
    logic [ID_W-1:0] twin_id, twin_pin_id;
    logic [ADDR_W-1:0] twin_address;
    logic [SIZE_W-1:0] twin_size;
    logic [LANES-1:0] twin_mask;
    logic [DATA_W-1:0] twin_data;
    logic [2:0] twin_opcode;
    m_vlsit_axi2tlul_wr_req #(.PARA_ADDR_W(ADDR_W), .PARA_DATA_W(DATA_W), .PARA_AXI_ID_W(ID_W))
    twin (
        .i_clk_main(clk), .i_rst_n_main(rst_n),
        .i_aw_valid(ax_valid), .o_aw_ready(twin_ax_ready), .i_aw_data(ax_payload),
        .i_w_valid(w_valid), .o_w_ready(twin_w_ready), .i_w_data(opposite_wlast_payload),
        .o_req_valid(twin_request_valid), .i_req_gnt(grant),
        .o_req_opcode(twin_opcode), .o_req_addr(twin_address), .o_req_size(twin_size),
        .o_req_mask(twin_mask), .o_req_data(twin_data), .o_req_instr(twin_instr),
        .o_alloc_en(twin_allocate), .o_alloc_gen(twin_synthetic), .o_alloc_id(twin_id),
        .o_alloc_last(twin_last), .i_alloc_ok(allocation_ok), .o_pin_valid(twin_pin_valid),
        .o_pin_id(twin_pin_id), .o_evt_axi_err(twin_error)
    );
    wire wlast_state_equivalent;
    assign wlast_state_equivalent =
        dut.reg_fsm_wr_current_state == twin.reg_fsm_wr_current_state &&
        (implementation_idle || {dut.reg_left, dut.reg_id} == {twin.reg_left, twin.reg_id}) &&
        (!implementation_continuing ||
          {dut.reg_addr, dut.reg_size, dut.reg_burst, dut.reg_len, dut.reg_instr} ==
          {twin.reg_addr, twin.reg_size, twin.reg_burst, twin.reg_len, twin.reg_instr});
    as_wlast_does_not_change_write_progress: assert property (@(posedge clk) disable iff (!rst_n)
        {ax_ready, w_ready, request_valid, allocate, synthetic, pin_valid} ==
        {twin_ax_ready, twin_w_ready, twin_request_valid, twin_allocate, twin_synthetic, twin_pin_valid} &&
        (!request_valid ||
         {request_opcode, request_address, request_size, request_mask, request_data, request_instruction} ==
         {twin_opcode, twin_address, twin_size, twin_mask, twin_data, twin_instr}) &&
        (!allocate || {allocated_id, allocated_last} == {twin_id, twin_last}) &&
        (!pin_valid || pin_id == twin_pin_id));
    as_wlast_error_event_matches_mismatch: assert property (@(posedge clk) disable iff (!rst_n)
        error_event == ((implementation_idle && ax_valid && reference_illegal) ||
                        (w_valid && w_ready && w_payload[W_W-1] != allocated_last)));
    c_wlast_early_consumed: cover property (@(posedge clk) disable iff (!rst_n)
        issued && w_payload[W_W-1] && !allocated_last && error_event);
    c_wlast_missing_tail_consumed: cover property (@(posedge clk) disable iff (!rst_n)
        issued && continuing && !w_payload[W_W-1] && allocated_last && error_event);
`endif

`ifdef Q3A_GEOM_MAX_INCR
    // One maximum-length INCR transfer ending exactly at the page edge.
    localparam logic [ADDR_W-1:0] MAX_START = ADDR_W'(4096 - 256 * LANES);
    logic max_header_seen, max_done;
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            max_header_seen <= 1'b0;
            max_done <= 1'b0;
        end else begin
            if (ax_valid && ax_ready) max_header_seen <= 1'b1;
            if (issued && continuing && allocated_last) max_done <= 1'b1;
        end
    end
    assume_maximum_incr_inputs: assume property (@(posedge clk) disable iff (!rst_n)
        allocation_ok && grant == request_valid && ax_valid == !max_header_seen &&
        head_address == MAX_START && head_size == BYTE_W && head_kind == 1 && head_len == 255 &&
        w_valid == (WRITE_PATH && !max_done) &&
        (!w_valid || (w_payload[W_W-1] == (continuing && ordinal == 255) &&
                      (&w_payload[DATA_W +: LANES]) && w_payload[DATA_W-1:0] == '0)));
    c_incr_256_last_at_page_end: cover property (@(posedge clk) disable iff (!rst_n)
        issued && continuing && ordinal == 255 && allocated_last &&
        request_address == ADDR_W'(4096 - LANES));
`endif

    c_fixed_unaligned_continuation: cover property (@(posedge clk) disable iff (!rst_n)
        issued && continuing && saved_kind == 0 && saved_size != 0 && saved_address[0]);
    c_incr_256_first: cover property (@(posedge clk) disable iff (!rst_n)
        issued && !continuing && head_kind == 1 && head_len == 255);
    c_incr_4k_exact_end: cover property (@(posedge clk) disable iff (!rst_n)
        issued && !continuing && head_kind == 1 && head_len == 255 &&
        head_size == BYTE_W && ((ADDR_W'(head_address[11:0]) >> head_size) << head_size) +
        ((ADDR_W'(head_len) + ADDR_W'(1)) << head_size) == ADDR_W'(4096));
    c_wrap_two_crosses_boundary: cover property (@(posedge clk) disable iff (!rst_n)
        issued && continuing && saved_kind == 2 && saved_len == 1 && raw_address < saved_address);
    c_wrap_four_crosses_boundary: cover property (@(posedge clk) disable iff (!rst_n)
        issued && continuing && saved_kind == 2 && saved_len == 3 && raw_address < saved_address);
    c_wrap_eight_crosses_boundary: cover property (@(posedge clk) disable iff (!rst_n)
        issued && continuing && saved_kind == 2 && saved_len == 7 && raw_address < saved_address);
    c_wrap_sixteen_crosses_boundary: cover property (@(posedge clk) disable iff (!rst_n)
        issued && continuing && saved_kind == 2 && saved_len == 15 && raw_address < saved_address);
endmodule
