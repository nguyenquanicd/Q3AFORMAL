// Include inside the Ibex four-state harness. Keep the upstream RTL unchanged.
logic started_q, released_last_sample_q, reset_done_q;
logic instr_pending_q, data_pending_q;

always_ff @(posedge clk_i) begin
  started_q <= 1'b1;
  released_last_sample_q <= rst_ni;
end

always_ff @(posedge clk_i or negedge rst_ni) begin
  if (!rst_ni) begin
    reset_done_q <= 1'b0;
    instr_pending_q <= 1'b0;
    data_pending_q <= 1'b0;
  end else begin
    reset_done_q <= 1'b1;
    instr_pending_q <= instr_gnt_i;
    data_pending_q <= data_gnt_i;
  end
end

Reset_M: assume property (@(posedge clk_i) rst_ni === (started_q === 1'b1));
StableReset_M: assume property (@(posedge clk_i)
  released_last_sample_q !== 1'b1 || reset_done_q === 1'b1);
StaticInputs_M: assume property (@(posedge clk_i)
  {hart_id_i, boot_addr_i, irq_software_i, irq_timer_i, irq_external_i, irq_fast_i, irq_nm_i, debug_req_i}
    === {32'b0, 32'h80000000, 20'b0} && fetch_enable_i === ibex_pkg::IbexMuBiOn);

// Each requested transaction is granted immediately and gets a response at the next sample.
`ifdef Q3A_IBEX_LOAD
localparam logic [31:0] Q3AInstructionWord = 32'h0000a183; // LW x3, 0(x1)
localparam logic [31:0] Q3AReadWord = 32'h89abcdef;
`elsif Q3A_IBEX_JUMP
localparam logic [31:0] Q3AInstructionWord = 32'h0100006f; // JAL x0, +16
localparam logic [31:0] Q3AReadWord = 32'b0;
`elsif Q3A_IBEX_C_ADDI
localparam logic [31:0] Q3AInstructionWord = 32'h00010185; // C.ADDI x3, 1 then C.NOP
localparam logic [31:0] Q3AReadWord = 32'b0;
`elsif Q3A_IBEX_MUL
localparam logic [31:0] Q3AInstructionWord = 32'h022081b3; // MUL x3, x1, x2
localparam logic [31:0] Q3AReadWord = 32'b0;
`else
localparam logic [31:0] Q3AInstructionWord = 32'h0020a023; // SW x2, 0(x1)
localparam logic [31:0] Q3AReadWord = 32'b0;
`endif

InstructionBus_M: assume property (@(posedge clk_i)
  instr_gnt_i === (rst_ni && instr_req_o === 1'b1)
  && instr_rvalid_i === (rst_ni && instr_pending_q === 1'b1)
  && instr_err_i === 1'b0 && instr_rdata_i === Q3AInstructionWord);
`ifdef Q3A_IBEX_MUL
DataBus_M: assume property (@(posedge clk_i)
  {data_gnt_i, data_rvalid_i, data_err_i} === 3'b0 && data_rdata_i === Q3AReadWord);
`else
DataBus_M: assume property (@(posedge clk_i)
  data_gnt_i === (rst_ni && data_req_o === 1'b1)
  && data_rvalid_i === (rst_ni && data_pending_q === 1'b1)
  && data_err_i === 1'b0 && data_rdata_i === Q3AReadWord);
`endif
RegisterInputs_M: assume property (@(posedge clk_i)
  rf_rdata_a_ecc_i === 32'h80000100 && rf_rdata_b_ecc_i === 32'h01234567);

`ifdef Q3A_IBEX_LOAD
c_load_writeback: cover property (@(posedge clk_i)
  (rst_ni && data_req_o && data_gnt_i && !data_we_o && data_be_o === 4'hf
    && data_addr_o === 32'h80000100)
  ##1 (data_rvalid_i && rf_we_wb_o && rf_waddr_wb_o === 5'd3 && rf_wdata_wb_ecc_o === Q3AReadWord));
`elsif Q3A_IBEX_JUMP
c_jump_redirect: cover property (@(posedge clk_i)
  (rst_ni && dut.pc_set && dut.pc_mux_id === ibex_pkg::PC_JUMP && dut.pc_id === 32'h80000080)
  ##[0:3] (instr_req_o && instr_gnt_i && instr_addr_o === 32'h80000090));
`elsif Q3A_IBEX_C_ADDI
p_compressed_addi_result: assert property (@(posedge clk_i)
  rst_ni && dut.instr_valid_id && dut.instr_is_compressed_id
  && rf_raddr_a_o === 5'd3 && rf_we_wb_o && rf_waddr_wb_o === 5'd3
  |-> rf_wdata_wb_ecc_o === 32'h80000101);
c_compressed_addi_writeback: cover property (@(posedge clk_i)
  rst_ni && dut.instr_valid_id && dut.instr_is_compressed_id
  && rf_raddr_a_o === 5'd3 && rf_we_wb_o && rf_waddr_wb_o === 5'd3
  && rf_wdata_wb_ecc_o === 32'h80000101);
`elsif Q3A_IBEX_MUL
p_multiply_result: assert property (@(posedge clk_i)
  rst_ni && dut.instr_valid_id && rf_we_wb_o && rf_waddr_wb_o === 5'd3
  |-> rf_wdata_wb_ecc_o === 32'ha3456700);
c_multiply_writeback: cover property (@(posedge clk_i)
  rst_ni && dut.instr_valid_id && rf_we_wb_o && rf_waddr_wb_o === 5'd3
  && rf_wdata_wb_ecc_o === 32'ha3456700);
`else
c_store_accepted: cover property (@(posedge clk_i)
  rst_ni && data_req_o && data_gnt_i && data_we_o && data_be_o === 4'hf
  && data_addr_o === 32'h80000100 && data_wdata_o === 32'h01234567);
`endif
