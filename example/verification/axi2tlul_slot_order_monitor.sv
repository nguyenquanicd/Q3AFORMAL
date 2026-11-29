// Reference age relation for one direction. It depends on slot lifetimes
// and accepted AXI IDs, without reading the DUT's linked-list pointers.
module axi2tlul_slot_order_monitor #(
    parameter int SLOT_COUNT = 4,
    parameter int ID_WIDTH = 1,
    localparam int SLOT_WIDTH = $clog2(SLOT_COUNT)
) (
    input logic clk, rst_n,
    input logic allocate,
    input logic [SLOT_WIDTH-1:0] allocation_slot,
    input logic [ID_WIDTH-1:0] allocation_id,
    input logic allocation_last,
    input logic retire,
    input logic [SLOT_WIDTH-1:0] retirement_slot,
    input logic [SLOT_COUNT-1:0] busy, pending, done,
    input logic complete,
    input logic [SLOT_WIDTH-1:0] completion_slot,
    output logic [SLOT_COUNT-1:0][ID_WIDTH-1:0] allocated_id,
    output logic [SLOT_COUNT-1:0] allocated_last,
    output logic [SLOT_COUNT-1:0][SLOT_COUNT-1:0] older_before,
    output logic reversed_pair_retiring_in_order
);
    for (genvar slot = 0; slot < SLOT_COUNT; slot = slot + 1) begin : g_reference_slot
        always_ff @(posedge clk or negedge rst_n) begin
            if (!rst_n) begin
                allocated_id[slot] <= '0;
                allocated_last[slot] <= 1'b0;
            end else if (allocate && allocation_slot == slot) begin
                allocated_id[slot] <= allocation_id;
                allocated_last[slot] <= allocation_last;
            end
        end
        for (genvar older = 0; older < SLOT_COUNT; older = older + 1) begin : g_age
            if (older == slot) begin : g_diagonal
                assign older_before[slot][older] = 1'b0;
            end else begin : g_pair
                always_ff @(posedge clk or negedge rst_n) begin
                    if (!rst_n) older_before[slot][older] <= 1'b0;
                    else if (retire && (retirement_slot == slot || retirement_slot == older))
                        older_before[slot][older] <= 1'b0;
                    else if (allocate && allocation_slot == slot)
                        older_before[slot][older] <= busy[older] && allocated_id[older] == allocation_id;
                    else if (allocate && allocation_slot == older)
                        older_before[slot][older] <= 1'b0;
                end
            end
        end
    end

    // Nonvacuity witness: a younger completed slot (1) must wait
    // behind the still-pending older slot (0) of the same ID.
    logic younger_completed_first, older_retired;
    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            younger_completed_first <= 1'b0;
            older_retired <= 1'b0;
        end else if (allocate && allocation_slot == 1) begin
            younger_completed_first <= 1'b0;
            older_retired <= 1'b0;
        end else begin
            if (complete && completion_slot == 1 && pending[1] && pending[0] && older_before[1][0])
                younger_completed_first <= 1'b1;
            if (retire && retirement_slot == 0 && younger_completed_first && busy[1] && done[1])
                older_retired <= 1'b1;
        end
    end
    assign reversed_pair_retiring_in_order = older_retired && retire && retirement_slot == 1 &&
        busy[1] && done[1];
endmodule
