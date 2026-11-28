module ibex_formal_wrapper import ibex_pkg::*; #(
  parameter bit                     PMPEnable        = 1'b0,
  parameter int unsigned            PMPGranularity   = 0,
  parameter int unsigned            PMPNumRegions    = 4,
  parameter ibex_pkg::pmp_cfg_t     PMPRstCfg[16]    = ibex_pkg::PmpCfgRst,
  parameter logic [33:0]            PMPRstAddr[16]   = ibex_pkg::PmpAddrRst,
  parameter ibex_pkg::pmp_mseccfg_t PMPRstMsecCfg    = ibex_pkg::PmpMseccfgRst,
  parameter int unsigned            MHPMCounterNum   = 0,
  parameter int unsigned            MHPMCounterWidth = 40,
  parameter bit                     RV32E            = 1'b0,
  parameter rv32m_e                 RV32M            = RV32MFast,
  parameter rv32b_e                 RV32B            = RV32BNone,
  parameter bit                     BranchTargetALU  = 1'b0,
  parameter bit                     WritebackStage   = 1'b0,
  parameter bit                     ICache           = 1'b0,
  parameter bit                     ICacheECC        = 1'b0,
  parameter int unsigned            BusSizeECC       = BUS_SIZE,
  parameter int unsigned            TagSizeECC       = IC_TAG_SIZE,
  parameter int unsigned            LineSizeECC      = IC_LINE_SIZE,
  parameter bit                     BranchPredictor  = 1'b0,
  parameter bit                     DbgTriggerEn     = 1'b0,
  parameter int unsigned            DbgHwBreakNum    = 1,
  parameter bit                     ResetAll         = 1'b0,
  parameter lfsr_seed_t             RndCnstLfsrSeed  = RndCnstLfsrSeedDefault,
  parameter lfsr_perm_t             RndCnstLfsrPerm  = RndCnstLfsrPermDefault,
  parameter bit                     SecureIbex       = 1'b0,
  parameter bit                     DummyInstructions= 1'b0,
  parameter bit                     RegFileECC       = 1'b0,
  parameter int unsigned            RegFileDataWidth = 32,
  parameter bit                     MemECC           = 1'b0,
  parameter int unsigned            MemDataWidth     = MemECC ? 32 + 7 : 32,
  parameter int unsigned            DmBaseAddr       = 32'h1A110000,
  parameter int unsigned            DmAddrMask       = 32'h00000FFF,
  parameter int unsigned            DmHaltAddr       = 32'h1A110800,
  parameter int unsigned            DmExceptionAddr  = 32'h1A110808,
  // mvendorid: encoding of manufacturer/provider
  parameter logic [31:0]            CsrMvendorId     = 32'b0,
  // marchid: encoding of base microarchitecture
  parameter logic [31:0]            CsrMimpId        = 32'b0
) (
  // Clock and Reset
  input  logic                         clk_i,
  input  logic                         rst_ni,

  input  logic [31:0]                  hart_id_i,
  input  logic [31:0]                  boot_addr_i,

  // Instruction memory interface
  output logic                         instr_req_o,
  input  logic                         instr_gnt_i,
  input  logic                         instr_rvalid_i,
  output logic [31:0]                  instr_addr_o,
  input  logic [MemDataWidth-1:0]      instr_rdata_i,
  input  logic                         instr_err_i,

  // Data memory interface
  output logic                         data_req_o,
  input  logic                         data_gnt_i,
  input  logic                         data_rvalid_i,
  output logic                         data_we_o,
  output logic [3:0]                   data_be_o,
  output logic [31:0]                  data_addr_o,
  output logic [MemDataWidth-1:0]      data_wdata_o,
  input  logic [MemDataWidth-1:0]      data_rdata_i,
  input  logic                         data_err_i,

  // Register file interface
  output logic                         dummy_instr_id_o,
  output logic                         dummy_instr_wb_o,
  output logic [4:0]                   rf_raddr_a_o,
  output logic [4:0]                   rf_raddr_b_o,
  output logic [4:0]                   rf_waddr_wb_o,
  output logic                         rf_we_wb_o,
  output logic [RegFileDataWidth-1:0]  rf_wdata_wb_ecc_o,
  input  logic [RegFileDataWidth-1:0]  rf_rdata_a_ecc_i,
  input  logic [RegFileDataWidth-1:0]  rf_rdata_b_ecc_i,

  // RAMs interface
  output logic [IC_NUM_WAYS-1:0]       ic_tag_req_o,
  output logic                         ic_tag_write_o,
  output logic [IC_INDEX_W-1:0]        ic_tag_addr_o,
  output logic [TagSizeECC-1:0]        ic_tag_wdata_o,
  input  logic [TagSizeECC-1:0]        ic_tag_rdata_i [IC_NUM_WAYS],
  output logic [IC_NUM_WAYS-1:0]       ic_data_req_o,
  output logic                         ic_data_write_o,
  output logic [IC_INDEX_W-1:0]        ic_data_addr_o,
  output logic [LineSizeECC-1:0]       ic_data_wdata_o,
  input  logic [LineSizeECC-1:0]       ic_data_rdata_i [IC_NUM_WAYS],
  input  logic                         ic_scr_key_valid_i,
  output logic                         ic_scr_key_req_o,

  // Interrupt inputs
  input  logic                         irq_software_i,
  input  logic                         irq_timer_i,
  input  logic                         irq_external_i,
  input  logic [14:0]                  irq_fast_i,
  input  logic                         irq_nm_i,       // non-maskable interrupt
  output logic                         irq_pending_o,

  // Debug Interface
  input  logic                         debug_req_i,
  output crash_dump_t                  crash_dump_o,
  // SEC_CM: EXCEPTION.CTRL_FLOW.LOCAL_ESC
  // SEC_CM: EXCEPTION.CTRL_FLOW.GLOBAL_ESC
  output logic                         double_fault_seen_o,

  // RISC-V Formal Interface
  // Does not comply with the coding standards of _i/_o suffixes, but follows
  // the convention of RISC-V Formal Interface Specification.


  // CPU Control Signals
  // SEC_CM: FETCH.CTRL.LC_GATED
  input  ibex_mubi_t                   fetch_enable_i,
  output logic                         alert_minor_o,
  output logic                         alert_major_internal_o,
  output logic                         alert_major_bus_o,
  output ibex_mubi_t                   core_busy_o
);
  ibex_core #(.PMPEnable(PMPEnable), .MHPMCounterNum(MHPMCounterNum), .RV32M(RV32M), .RV32B(RV32B), .SecureIbex(SecureIbex), .DummyInstructions(DummyInstructions), .WritebackStage(WritebackStage), .ResetAll(ResetAll), .BranchTargetALU(BranchTargetALU), .BranchPredictor(BranchPredictor), .ICache(ICache), .DbgTriggerEn(DbgTriggerEn)) dut (
    .clk_i(clk_i),
    .rst_ni(rst_ni),
    .hart_id_i(hart_id_i),
    .boot_addr_i(boot_addr_i),
    .instr_req_o(instr_req_o),
    .instr_gnt_i(instr_gnt_i),
    .instr_rvalid_i(instr_rvalid_i),
    .instr_addr_o(instr_addr_o),
    .instr_rdata_i(instr_rdata_i),
    .instr_err_i(instr_err_i),
    .data_req_o(data_req_o),
    .data_gnt_i(data_gnt_i),
    .data_rvalid_i(data_rvalid_i),
    .data_we_o(data_we_o),
    .data_be_o(data_be_o),
    .data_addr_o(data_addr_o),
    .data_wdata_o(data_wdata_o),
    .data_rdata_i(data_rdata_i),
    .data_err_i(data_err_i),
    .dummy_instr_id_o(dummy_instr_id_o),
    .dummy_instr_wb_o(dummy_instr_wb_o),
    .rf_raddr_a_o(rf_raddr_a_o),
    .rf_raddr_b_o(rf_raddr_b_o),
    .rf_waddr_wb_o(rf_waddr_wb_o),
    .rf_we_wb_o(rf_we_wb_o),
    .rf_wdata_wb_ecc_o(rf_wdata_wb_ecc_o),
    .rf_rdata_a_ecc_i(rf_rdata_a_ecc_i),
    .rf_rdata_b_ecc_i(rf_rdata_b_ecc_i),
    .ic_tag_req_o(ic_tag_req_o),
    .ic_tag_write_o(ic_tag_write_o),
    .ic_tag_addr_o(ic_tag_addr_o),
    .ic_tag_wdata_o(ic_tag_wdata_o),
    .ic_tag_rdata_i(ic_tag_rdata_i),
    .ic_data_req_o(ic_data_req_o),
    .ic_data_write_o(ic_data_write_o),
    .ic_data_addr_o(ic_data_addr_o),
    .ic_data_wdata_o(ic_data_wdata_o),
    .ic_data_rdata_i(ic_data_rdata_i),
    .ic_scr_key_valid_i(ic_scr_key_valid_i),
    .ic_scr_key_req_o(ic_scr_key_req_o),
    .irq_software_i(irq_software_i),
    .irq_timer_i(irq_timer_i),
    .irq_external_i(irq_external_i),
    .irq_fast_i(irq_fast_i),
    .irq_nm_i(irq_nm_i),
    .irq_pending_o(irq_pending_o),
    .debug_req_i(debug_req_i),
    .crash_dump_o(crash_dump_o),
    .double_fault_seen_o(double_fault_seen_o),
    .fetch_enable_i(fetch_enable_i),
    .alert_minor_o(alert_minor_o),
    .alert_major_internal_o(alert_major_internal_o),
    .alert_major_bus_o(alert_major_bus_o),
    .core_busy_o(core_busy_o)
  );
  p_fetch_word_aligned: assert property (@(posedge clk_i) instr_req_o |-> instr_addr_o[1:0] == 2'b00);
  c_fetch_request: cover property (@(posedge clk_i) !rst_ni ##1 rst_ni ##[1:8] instr_req_o);
  p_data_word_aligned: assert property (@(posedge clk_i) data_req_o |-> data_addr_o[1:0] == 2'b00);
  c_data_write: cover property (@(posedge clk_i) !rst_ni ##1 rst_ni ##[1:12] (data_req_o && data_we_o && data_be_o == 4'b1111));
// Include inside the Secure Ibex harness. Instruction and data words stay symbolic.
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
    instr_pending_q <= instr_gnt_i || (instr_pending_q && !instr_rvalid_i);
    data_pending_q <= data_gnt_i || (data_pending_q && !data_rvalid_i);
  end
end

StartupReset_M: assume property (@(posedge clk_i) rst_ni === (started_q === 1'b1));
StableReset_M: assume property (@(posedge clk_i)
  released_last_sample_q !== 1'b1 || reset_done_q === 1'b1);
StaticInputs_M: assume property (@(posedge clk_i)
  {hart_id_i, boot_addr_i, irq_software_i, irq_timer_i, irq_external_i, irq_fast_i, irq_nm_i, debug_req_i}
    === {32'b0, 32'h80000000, 20'b0} && fetch_enable_i === ibex_pkg::IbexMuBiOn);

// Permit arbitrary wait states, at most one outstanding request per port and
// a new grant on the same sample as a response to the previous request.
KnownInputs_M: assume property (@(posedge clk_i)
  !$isunknown({instr_gnt_i, instr_rvalid_i, instr_err_i, instr_rdata_i,
               data_gnt_i, data_rvalid_i, data_err_i, data_rdata_i,
               rf_rdata_a_ecc_i, rf_rdata_b_ecc_i, ic_scr_key_valid_i}));
InstructionBus_M: assume property (@(posedge clk_i)
  (!instr_gnt_i || (rst_ni && instr_req_o === 1'b1 && (!instr_pending_q || instr_rvalid_i)))
  && (!instr_rvalid_i || (rst_ni && instr_pending_q))
  && (instr_rvalid_i || !instr_err_i));
DataBus_M: assume property (@(posedge clk_i)
  (!data_gnt_i || (rst_ni && data_req_o === 1'b1 && (!data_pending_q || data_rvalid_i)))
  && (!data_rvalid_i || (rst_ni && data_pending_q))
  && (data_rvalid_i || !data_err_i));

c_symbolic_instruction_response: cover property (@(posedge clk_i) rst_ni && instr_rvalid_i);
c_symbolic_data_response: cover property (@(posedge clk_i) rst_ni && data_rvalid_i);

endmodule







