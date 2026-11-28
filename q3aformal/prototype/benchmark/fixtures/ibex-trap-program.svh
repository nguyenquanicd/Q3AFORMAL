// Connect the instruction bus to trap_grant, trap_response_q, and trap_word_q.
// The unchanged core must use the baseline boot address and no instruction cache.
logic trap_started_q, trap_released_q, trap_reset_done_q;
logic trap_response_q;
logic [31:0] trap_word_q;
wire trap_grant = rst_ni && instr_req_o === 1'b1;
`ifdef Q3A_IBEX_INSTR_ACCESS
logic trap_instruction_fault_q;
`ifdef Q3A_IBEX_INSTR_ACCESS_OK
wire trap_instruction_error = 1'b0;
`else
wire trap_instruction_error = trap_response_q && trap_instruction_fault_q;
`endif
always_ff @(posedge clk_i or negedge rst_ni) begin
  if (!rst_ni) trap_instruction_fault_q <= 1'b0;
  else if (trap_grant)
    trap_instruction_fault_q <= instr_addr_o === 32'h80000080;
end
`endif

`ifdef Q3A_IBEX_DATA_ACCESS
localparam logic [31:0] TrapDataAddress = 32'h00000100;
`ifdef Q3A_IBEX_DATA_STORE
localparam logic TrapDataWrite = 1'b1;
localparam logic [31:0] TrapDataCause = 32'd7;
`else
localparam logic TrapDataWrite = 1'b0;
localparam logic [31:0] TrapDataCause = 32'd5;
`endif
wire trap_data_grant = rst_ni && data_req_o === 1'b1;
logic trap_data_response_q;
always_ff @(posedge clk_i or negedge rst_ni) begin
  if (!rst_ni) trap_data_response_q <= 1'b0;
  else         trap_data_response_q <= trap_data_grant;
end
`ifdef Q3A_IBEX_DATA_ACCESS_OK
wire trap_data_error = 1'b0;
`else
wire trap_data_error = trap_data_response_q;
`endif
`endif

always_ff @(posedge clk_i) begin
  trap_started_q <= 1'b1;
  trap_released_q <= rst_ni;
end

always_ff @(posedge clk_i or negedge rst_ni) begin
  if (!rst_ni) begin
    trap_response_q <= 1'b0;
    trap_word_q <= 32'h00000013;
    trap_reset_done_q <= 1'b0;
  end else begin
    trap_response_q <= trap_grant;
    trap_reset_done_q <= 1'b1;
    if (trap_grant) begin
      case (instr_addr_o)
`ifdef Q3A_IBEX_SOFTWARE_IRQ
        32'h80000080: trap_word_q <= 32'h30446073; // CSRRSI x0, mie, 8
`ifndef Q3A_IBEX_IRQ_MASKED
        32'h80000084: trap_word_q <= 32'h30046073; // CSRRSI x0, mstatus, 8
`endif
        32'h8000000c: trap_word_q <= 32'h34202273; // CSRRS x4, mcause, x0
`elsif Q3A_IBEX_DEBUG_RETURN
        32'h80000080: trap_word_q <= 32'h01100313; // ADDI x6, x0, 17
        32'h80000084: trap_word_q <= 32'h02200313; // ADDI x6, x0, 34
        32'h80000088: trap_word_q <= 32'h03300313; // ADDI x6, x0, 51
`ifdef Q3A_IBEX_DEBUG_PROGRAM_TRIGGER
        32'h8000008c: trap_word_q <= 32'h01000067; // JALR x0, x0, 16
        32'h00000010: trap_word_q <= 32'h05500393; // ADDI x7, x0, 85
`else
        32'h8000008c: trap_word_q <= 32'h04400313; // ADDI x6, x0, 68
`endif
        32'h1a110800: trap_word_q <= 32'h7b002273; // CSRRS x4, dcsr, x0
        32'h1a110804: trap_word_q <= 32'h7b1022f3; // CSRRS x5, dpc, x0
`ifdef Q3A_IBEX_DEBUG_PROGRAM_TRIGGER
        32'h1a110808: trap_word_q <= 32'h7a285073; // CSRRWI x0, tdata2, 16
`ifdef Q3A_IBEX_DEBUG_TRIGGER_MASKED
        32'h1a11080c: trap_word_q <= 32'h7a105073; // CSRRWI x0, tdata1, 0
`else
        32'h1a11080c: trap_word_q <= 32'h7a125073; // CSRRWI x0, tdata1, 4
`endif
        32'h1a110810: trap_word_q <= 32'h7b200073; // DRET
`else
        32'h1a110808: trap_word_q <= 32'h7b200073; // DRET
`endif
`elsif Q3A_IBEX_INSTR_ACCESS
        32'h80000080: trap_word_q <= 32'h02a00193; // ADDI x3, x0, 42
        32'h80000000: trap_word_q <= 32'h34202273; // CSRRS x4, mcause, x0
        32'h80000004: trap_word_q <= 32'h341022f3; // CSRRS x5, mepc, x0
        32'h80000008: trap_word_q <= 32'h34302373; // CSRRS x6, mtval, x0
`elsif Q3A_IBEX_BRANCH
`ifdef Q3A_IBEX_BRANCH_NOT_TAKEN
        32'h80000080: trap_word_q <= 32'h00001863; // BNE x0, x0, +16
`else
        32'h80000080: trap_word_q <= 32'h00000863; // BEQ x0, x0, +16
`endif
        32'h80000084: trap_word_q <= 32'h01100193; // ADDI x3, x0, 17
`ifdef Q3A_IBEX_BRANCH_NOT_TAKEN
        32'h80000088: trap_word_q <= 32'h0000006f; // JAL x0, 0
`endif
        32'h80000090: trap_word_q <= 32'h02a00193; // ADDI x3, x0, 42
`elsif Q3A_IBEX_DATA_ACCESS
`ifdef Q3A_IBEX_DATA_STORE
        32'h80000080: trap_word_q <= 32'h10002023; // SW x0, 256(x0)
`else
        32'h80000080: trap_word_q <= 32'h10002183; // LW x3, 256(x0)
`endif
        32'h80000084: trap_word_q <= 32'h02a00393; // ADDI x7, x0, 42
        32'h80000000: trap_word_q <= 32'h34202273; // CSRRS x4, mcause, x0
        32'h80000004: trap_word_q <= 32'h341022f3; // CSRRS x5, mepc, x0
        32'h80000008: trap_word_q <= 32'h34302373; // CSRRS x6, mtval, x0
`else
`ifdef Q3A_IBEX_DRET_OUTSIDE_DEBUG
        32'h80000080: trap_word_q <= 32'h7b200073; // DRET outside Debug Mode
`else
        32'h80000080: trap_word_q <= 32'h00000000; // Illegal compressed encoding
`endif
        32'h80000000: trap_word_q <= 32'h34202273; // CSRRS x4, mcause, x0
        32'h80000004: trap_word_q <= 32'h341022f3; // CSRRS x5, mepc, x0
`endif
        default:      trap_word_q <= 32'h00000013; // ADDI x0, x0, 0
      endcase
    end
  end
end

TrapReset_M: assume property (@(posedge clk_i) rst_ni === (trap_started_q === 1'b1));
TrapStableReset_M: assume property (@(posedge clk_i)
  trap_released_q !== 1'b1 || trap_reset_done_q === 1'b1);
TrapStaticInputs_M: assume property (@(posedge clk_i)
  {hart_id_i, boot_addr_i, irq_timer_i, irq_external_i, irq_fast_i, irq_nm_i}
    === {32'b0, 32'h80000000, 18'b0}
  && {instr_err_i, data_gnt_i, data_rvalid_i, data_err_i} === 4'b0
  && fetch_enable_i === ibex_pkg::IbexMuBiOn);

`ifndef Q3A_IBEX_DEBUG_RETURN
TrapDebugRequest_M: assume property (@(posedge clk_i) debug_req_i === 1'b0);
`endif

`ifdef Q3A_IBEX_SOFTWARE_IRQ
TrapSoftwareIrq_M: assume property (@(posedge clk_i) irq_software_i === 1'b1);
p_software_irq_requires_global_enable: assert property (@(posedge clk_i)
  rst_ni && dut.pc_set && dut.pc_mux_id === ibex_pkg::PC_EXC &&
  dut.exc_pc_mux_id === ibex_pkg::EXC_PC_IRQ |-> dut.csr_mstatus_mie === 1'b1);
c_software_irq_pending_masked: cover property (@(posedge clk_i)
  rst_ni && irq_pending_o === 1'b1 && dut.csr_mstatus_mie === 1'b0);
c_software_irq_handler: cover property (@(posedge clk_i)
  (rst_ni && trap_grant && instr_addr_o === 32'h8000000c)
  ##[1:8] (rf_we_wb_o && rf_waddr_wb_o === 5'd4 && rf_wdata_wb_ecc_o === 32'h80000003));
`elsif Q3A_IBEX_DEBUG_RETURN
TrapSoftwareIrq_M: assume property (@(posedge clk_i) irq_software_i === 1'b0);
TrapDebugRequestKnown_M: assume property (@(posedge clk_i) !$isunknown(debug_req_i));
wire trap_debug_return = dut.pc_set && dut.pc_mux_id === ibex_pkg::PC_DRET;
p_debug_return_requires_debug_mode: assert property (@(posedge clk_i)
  rst_ni && trap_debug_return |-> dut.debug_mode === 1'b1);
p_debug_return_exits_debug_mode: assert property (@(posedge clk_i)
  rst_ni && trap_debug_return |=> dut.debug_mode === 1'b0);
c_debug_halt_and_return: cover property (@(posedge clk_i)
  (rst_ni && trap_grant && instr_addr_o === 32'h1a110800)
  ##[1:8] (rf_we_wb_o && rf_waddr_wb_o === 5'd4 && rf_wdata_wb_ecc_o[8:6] === 3'd3)
  ##[1:4] (rf_we_wb_o && rf_waddr_wb_o === 5'd5 && rf_wdata_wb_ecc_o === 32'h80000088)
  ##[1:8] (trap_debug_return && trap_grant && instr_addr_o === 32'h80000088)
  ##[1:8] (dut.debug_mode === 1'b0 && rf_we_wb_o && rf_waddr_wb_o === 5'd6
           && rf_wdata_wb_ecc_o === 32'd51));
`ifdef Q3A_IBEX_DEBUG_PROGRAM_TRIGGER
c_debug_hardware_trigger: cover property (@(posedge clk_i)
  (trap_debug_return && dut.csr_depc === 32'h80000088)
  ##[1:12] (debug_req_i === 1'b0 && trap_grant && instr_addr_o === 32'h1a110800)
  ##[1:8] (rf_we_wb_o && rf_waddr_wb_o === 5'd4 && rf_wdata_wb_ecc_o[8:6] === 3'd2)
  ##[1:4] (rf_we_wb_o && rf_waddr_wb_o === 5'd5 && rf_wdata_wb_ecc_o === 32'h00000010));
c_debug_trigger_target_writeback: cover property (@(posedge clk_i)
  rst_ni && dut.debug_mode === 1'b0 && rf_we_wb_o && rf_waddr_wb_o === 5'd7
  && rf_wdata_wb_ecc_o === 32'd85);
`endif
`elsif Q3A_IBEX_INSTR_ACCESS
TrapSoftwareIrq_M: assume property (@(posedge clk_i) irq_software_i === 1'b0);
logic trap_instruction_fault_seen_q;
always_ff @(posedge clk_i or negedge rst_ni) begin
  if (!rst_ni) trap_instruction_fault_seen_q <= 1'b0;
  else if (trap_instruction_error) trap_instruction_fault_seen_q <= 1'b1;
end
p_instruction_access_fault_no_writeback: assert property (@(posedge clk_i)
  rst_ni && (trap_instruction_error || trap_instruction_fault_seen_q)
  |-> !(rf_we_wb_o && rf_waddr_wb_o === 5'd3));
c_instruction_access_fault_handler: cover property (@(posedge clk_i)
  (trap_grant && instr_addr_o === 32'h80000080)
  ##1 trap_instruction_error
  ##[1:8] (trap_grant && instr_addr_o === 32'h80000000)
  ##[1:8] (rf_we_wb_o && rf_waddr_wb_o === 5'd4 && rf_wdata_wb_ecc_o === 32'd1)
  ##[1:4] (rf_we_wb_o && rf_waddr_wb_o === 5'd5 && rf_wdata_wb_ecc_o === 32'h80000080)
  ##[1:4] (rf_we_wb_o && rf_waddr_wb_o === 5'd6 && rf_wdata_wb_ecc_o === 32'h80000080));
c_instruction_access_success_writeback: cover property (@(posedge clk_i)
  trap_grant && instr_addr_o === 32'h80000080
  ##[1:8] (rf_we_wb_o && rf_waddr_wb_o === 5'd3 && rf_wdata_wb_ecc_o === 32'd42));
`elsif Q3A_IBEX_BRANCH
c_branch_taken_target_writeback: cover property (@(posedge clk_i)
  (trap_grant && instr_addr_o === 32'h80000080)
  ##[1:16] (rf_we_wb_o && rf_waddr_wb_o === 5'd3 && rf_wdata_wb_ecc_o === 32'd42));
c_branch_fallthrough_writeback: cover property (@(posedge clk_i)
  (trap_grant && instr_addr_o === 32'h80000080)
  ##[1:8] (rf_we_wb_o && rf_waddr_wb_o === 5'd3 && rf_wdata_wb_ecc_o === 32'd17));
`elsif Q3A_IBEX_DATA_ACCESS
TrapSoftwareIrq_M: assume property (@(posedge clk_i) irq_software_i === 1'b0);
TrapDataRegisterReads_M: assume property (@(posedge clk_i)
  {rf_rdata_a_ecc_i, rf_rdata_b_ecc_i} === 64'b0);
wire trap_data_request = trap_data_grant && data_addr_o === TrapDataAddress
  && data_we_o === TrapDataWrite && data_be_o === 4'b1111;
wire trap_next_writeback = rf_we_wb_o && rf_waddr_wb_o === 5'd7;
c_data_access_fault_handler: cover property (@(posedge clk_i)
  trap_data_request ##1 trap_data_error
  ##[1:8] (trap_grant && instr_addr_o === 32'h80000000)
  ##[1:8] (rf_we_wb_o && rf_waddr_wb_o === 5'd4 && rf_wdata_wb_ecc_o === TrapDataCause)
  ##[1:4] (rf_we_wb_o && rf_waddr_wb_o === 5'd5 && rf_wdata_wb_ecc_o === 32'h80000080)
  ##[1:4] (rf_we_wb_o && rf_waddr_wb_o === 5'd6 && rf_wdata_wb_ecc_o === TrapDataAddress));
`ifndef Q3A_IBEX_DATA_ACCESS_OK
// Only the faulting load and its following instruction can write x3 and x7.
logic trap_faulting_access_q;
always_ff @(posedge clk_i or negedge rst_ni) begin
  if (!rst_ni) trap_faulting_access_q <= 1'b0;
  else if (trap_data_request) trap_faulting_access_q <= 1'b1;
end
p_data_fault_no_younger_writeback: assert property (@(posedge clk_i)
  rst_ni && (trap_data_request || trap_faulting_access_q) |-> !trap_next_writeback);
`ifndef Q3A_IBEX_DATA_STORE
p_faulted_load_no_writeback: assert property (@(posedge clk_i)
  rst_ni && (trap_data_request || trap_faulting_access_q)
  |-> !(rf_we_wb_o && rf_waddr_wb_o === 5'd3));
`endif
`endif
`ifdef Q3A_IBEX_DATA_STORE
c_data_store_following_writeback: cover property (@(posedge clk_i)
  trap_data_request ##1 (trap_data_response_q && !trap_data_error)
  ##[0:8] (trap_next_writeback && rf_wdata_wb_ecc_o === 32'd42));
`else
c_data_load_writeback: cover property (@(posedge clk_i)
  trap_data_request ##1 (trap_data_response_q && !trap_data_error)
  ##[0:4] (rf_we_wb_o && rf_waddr_wb_o === 5'd3 && rf_wdata_wb_ecc_o === 32'h89abcdef));
`endif
c_data_access_handler_fetch: cover property (@(posedge clk_i)
  rst_ni && trap_grant && instr_addr_o === 32'h80000000);
`else
TrapSoftwareIrq_M: assume property (@(posedge clk_i) irq_software_i === 1'b0);
c_illegal_instruction_handler: cover property (@(posedge clk_i)
  (rst_ni && trap_grant && instr_addr_o === 32'h80000000)
  ##[1:8] (rf_we_wb_o && rf_waddr_wb_o === 5'd4 && rf_wdata_wb_ecc_o === 32'h00000002)
  ##[1:4] (rf_we_wb_o && rf_waddr_wb_o === 5'd5 && rf_wdata_wb_ecc_o === 32'h80000080));
`endif
