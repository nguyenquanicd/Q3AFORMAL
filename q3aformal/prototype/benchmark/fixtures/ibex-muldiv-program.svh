// Reserve x1 and x2 for the operands and execute one M-extension instruction at boot.
localparam logic [31:0] MulDivInstruction = `Q3A_MULDIV_INSN;
localparam logic [31:0] MulDivLeft = `Q3A_MULDIV_LEFT;
localparam logic [31:0] MulDivRight = `Q3A_MULDIV_RIGHT;
localparam logic [31:0] MulDivExpected = `Q3A_MULDIV_EXPECTED;

logic muldiv_started_q, muldiv_released_q, muldiv_reset_done_q;
logic muldiv_response_q, muldiv_written_q;
logic [31:0] muldiv_word_q;
wire muldiv_grant = rst_ni && instr_req_o === 1'b1;
wire [31:0] muldiv_rf_a = rf_raddr_a_o === 5'd1 ? MulDivLeft : 32'b0;
wire [31:0] muldiv_rf_b = rf_raddr_b_o === 5'd2 ? MulDivRight : 32'b0;
wire muldiv_writeback = rst_ni && rf_we_wb_o && rf_waddr_wb_o === 5'd3;

always_ff @(posedge clk_i) begin
  muldiv_started_q <= 1'b1;
  muldiv_released_q <= rst_ni;
end

always_ff @(posedge clk_i or negedge rst_ni) begin
  if (!rst_ni) begin
    muldiv_response_q <= 1'b0;
    muldiv_word_q <= 32'h00000013;
    muldiv_reset_done_q <= 1'b0;
    muldiv_written_q <= 1'b0;
  end else begin
    muldiv_response_q <= muldiv_grant;
    muldiv_reset_done_q <= 1'b1;
    if (muldiv_grant)
      muldiv_word_q <= instr_addr_o === 32'h80000080 ? MulDivInstruction : 32'h00000013;
    if (muldiv_writeback)
      muldiv_written_q <= 1'b1;
  end
end

MulDivReset_M: assume property (@(posedge clk_i) rst_ni === (muldiv_started_q === 1'b1));
MulDivStableReset_M: assume property (@(posedge clk_i)
  muldiv_released_q !== 1'b1 || muldiv_reset_done_q === 1'b1);
MulDivEnvironment_M: assume property (@(posedge clk_i)
  {hart_id_i, boot_addr_i, irq_software_i, irq_timer_i, irq_external_i, irq_fast_i, irq_nm_i, debug_req_i}
    === {32'b0, 32'h80000000, 20'b0}
  && {instr_err_i, data_gnt_i, data_rvalid_i, data_err_i} === 4'b0
  && fetch_enable_i === ibex_pkg::IbexMuBiOn);

p_muldiv_result: assert property (@(posedge clk_i)
  muldiv_writeback |-> rf_wdata_wb_ecc_o === MulDivExpected);
p_muldiv_writeback_once: assert property (@(posedge clk_i)
  muldiv_writeback |-> muldiv_written_q === 1'b0);
c_muldiv_completed: cover property (@(posedge clk_i)
  (muldiv_grant && instr_addr_o === 32'h80000080)
  ##[1:60] (muldiv_writeback && rf_wdata_wb_ecc_o === MulDivExpected));
