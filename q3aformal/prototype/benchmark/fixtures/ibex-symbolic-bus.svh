// Include inside the Secure Ibex harness. Instruction and data words stay symbolic.
logic started_q, released_last_sample_q, reset_done_q;
logic [1:0] instr_pending_q;
logic data_pending_q;
`ifdef Q3A_IBEX_TWO_FETCHES
localparam logic [1:0] InstructionLimit = 2'd2;
`else
localparam logic [1:0] InstructionLimit = 2'd1;
`endif

always_ff @(posedge clk_i) begin
  started_q <= 1'b1;
  released_last_sample_q <= rst_ni;
end

always_ff @(posedge clk_i or negedge rst_ni) begin
  if (!rst_ni) begin
    reset_done_q <= 1'b0;
    instr_pending_q <= 2'd0;
    data_pending_q <= 1'b0;
  end else begin
    reset_done_q <= 1'b1;
    instr_pending_q <= instr_pending_q + {1'b0, instr_gnt_i} - {1'b0, instr_rvalid_i};
    data_pending_q <= data_gnt_i || (data_pending_q && !data_rvalid_i);
  end
end

StartupReset_M: assume property (@(posedge clk_i) rst_ni === (started_q === 1'b1));
StableReset_M: assume property (@(posedge clk_i)
  released_last_sample_q !== 1'b1 || reset_done_q === 1'b1);
StaticInputs_M: assume property (@(posedge clk_i)
  {hart_id_i, boot_addr_i, irq_software_i, irq_timer_i, irq_external_i, irq_fast_i, irq_nm_i, debug_req_i}
    === {32'b0, 32'h80000000, 20'b0} && fetch_enable_i === ibex_pkg::IbexMuBiOn);

// Permit arbitrary wait states and simultaneous grant and response.
KnownInputs_M: assume property (@(posedge clk_i)
  !$isunknown({instr_gnt_i, instr_rvalid_i, instr_err_i, instr_rdata_i,
               data_gnt_i, data_rvalid_i, data_err_i, data_rdata_i,
               rf_rdata_a_ecc_i, rf_rdata_b_ecc_i}));
InstructionBus_M: assume property (@(posedge clk_i)
  (!instr_gnt_i || (rst_ni && instr_req_o === 1'b1
                    && (instr_pending_q < InstructionLimit || instr_rvalid_i)))
  && (!instr_rvalid_i || (rst_ni && instr_pending_q !== 2'd0))
  && (instr_rvalid_i || !instr_err_i));
DataBus_M: assume property (@(posedge clk_i)
  (!data_gnt_i || (rst_ni && data_req_o === 1'b1 && (!data_pending_q || data_rvalid_i)))
  && (!data_rvalid_i || (rst_ni && data_pending_q))
  && (data_rvalid_i || !data_err_i));

c_symbolic_instruction_response: cover property (@(posedge clk_i) rst_ni && instr_rvalid_i);
c_symbolic_data_response: cover property (@(posedge clk_i) rst_ni && data_rvalid_i);
c_symbolic_stalled_response: cover property (@(posedge clk_i)
  (rst_ni && instr_req_o && !instr_gnt_i)
  ##1 (instr_req_o && instr_gnt_i)
  ##1 (instr_pending_q && !instr_rvalid_i)
  ##1 instr_rvalid_i);

`ifdef Q3A_IBEX_TWO_FETCHES
wire [1:0] prefetch_pending =
  dut.if_stage_i.gen_prefetch_buffer.prefetch_buffer_i.rdata_outstanding_q;
p_fetch_pending_count: assert property (@(posedge clk_i) rst_ni |->
  instr_pending_q === ({1'b0, prefetch_pending[0]} + {1'b0, prefetch_pending[1]}));
c_fetch_two_pending: cover property (@(posedge clk_i)
  rst_ni && instr_pending_q === 2'd2 && prefetch_pending === 2'b11);
c_fetch_drain_two: cover property (@(posedge clk_i)
  (rst_ni && instr_pending_q === 2'd2 && instr_rvalid_i && !instr_gnt_i)
  ##1 (instr_pending_q === 2'd1 && instr_rvalid_i && !instr_gnt_i)
  ##1 (instr_pending_q === 2'd0));

`ifdef Q3A_IBEX_FETCH_REDIRECT
logic [1:0] stale_fetches_q;
wire prefetch_fifo_valid =
  dut.if_stage_i.gen_prefetch_buffer.prefetch_buffer_i.fifo_valid;
always_ff @(posedge clk_i or negedge rst_ni) begin
  if (!rst_ni)
    stale_fetches_q <= 2'd0;
  else if (dut.pc_set)
    stale_fetches_q <= instr_pending_q - {1'b0, instr_rvalid_i};
  else if (instr_rvalid_i && stale_fetches_q !== 2'd0)
    stale_fetches_q <= stale_fetches_q - 2'd1;
end

// Track already-granted fetches whose responses arrive after a redirect.
p_redirect_discards_old_response: assert property (@(posedge clk_i)
  rst_ni && stale_fetches_q !== 2'd0 && instr_rvalid_i |-> prefetch_fifo_valid === 1'b0);
c_redirect_discards_old_response: cover property (@(posedge clk_i)
  (rst_ni && dut.pc_set && dut.pc_mux_id === ibex_pkg::PC_JUMP
    && instr_pending_q !== 2'd0 && !instr_rvalid_i)
  ##[1:3] (stale_fetches_q !== 2'd0 && instr_rvalid_i && prefetch_fifo_valid === 1'b0));
`endif

`ifdef Q3A_IBEX_FETCH_ORDER
logic [1:0] fetch_responses_q;
logic first_write_seen_q;
wire write_first = rf_we_wb_o && rf_waddr_wb_o === 5'd3;
wire write_second = rf_we_wb_o && rf_waddr_wb_o === 5'd4;
always_ff @(posedge clk_i or negedge rst_ni) begin
  if (!rst_ni) begin
    fetch_responses_q <= 2'd0;
    first_write_seen_q <= 1'b0;
  end else begin
    if (instr_rvalid_i && fetch_responses_q < 2'd2)
      fetch_responses_q <= fetch_responses_q + 2'd1;
    first_write_seen_q <= first_write_seen_q || write_first;
  end
end

// Wire the DUT's 32-bit instr_rdata_i port to this responder in ordering mode.
wire [31:0] ordered_instruction_word =
  fetch_responses_q === 2'd0 ? 32'h00100193 : // ADDI x3, x0, 1
  fetch_responses_q === 2'd1 ? 32'h00200213 : // ADDI x4, x0, 2
                             32'h00000013; // NOP
OrderedResponse_M: assume property (@(posedge clk_i) instr_err_i === 1'b0);
ZeroRegister_M: assume property (@(posedge clk_i)
  (rf_raddr_a_o !== 5'd0 || rf_rdata_a_ecc_i === 32'd0) &&
  (rf_raddr_b_o !== 5'd0 || rf_rdata_b_ecc_i === 32'd0));
p_fetch_write_order: assert property (@(posedge clk_i)
  rst_ni && write_second |-> first_write_seen_q && rf_wdata_wb_ecc_o === 32'd2 &&
  dut.pc_id === 32'h80000084);
c_fetch_ordered_writeback: cover property (@(posedge clk_i)
  (rst_ni && instr_pending_q === 2'd2)
  ##[1:4] (write_first && rf_wdata_wb_ecc_o === 32'd1 && dut.pc_id === 32'h80000080)
  ##[1:4] (write_second && rf_wdata_wb_ecc_o === 32'd2 && dut.pc_id === 32'h80000084));
`endif
`endif
