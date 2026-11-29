# Formal plan gate record / Biên bản duyệt kế hoạch formal

- **Decision:** G0 approved to implement the SVA/property plan and run Q3AFORMAL.
- **Evidence:** User instruction in Codex chat on 2026-11-29: “write all SVA as the proposed plan and perform formal verification with Q3AFORMAL installed on this laptop,” following the earlier approved CFG-FORMAL settings and SVA subset.
- **Approved profile:** CFG-FORMAL: 32-bit data/address, 1-bit AXI ID, 4 read and 4 write slots, 2 read and 2 write ID contexts, TL source width 3, A-user width 18, array storage; run arbitration modes 0/1/2 separately where supported.
- **Approved Q3A subset:** case/casez, positive bounded repetition, and guarded `$past`; multi-clock, unbounded liveness, and `disable iff` remain out of scope.
- **Approved port-width behavior:** require exact widths and reject mismatches.
- **Assumption handling:** unresolved ASM-002, ASM-004, ASM-006–017 are not silently promoted to approved facts. Properties depending on them are deferred or labeled conditional; normative, internally consistent requirements may still be checked.
- **RTL scope:** use the byte-identical snapshot in `design/rtl`; do not modify RTL.
- **Expected result scope:** report each property as proved, counterexample, covered, unknown, unsupported, or not run. A Q3A proof is scoped to the source-derived Transition Intermediate Representation (T-IR), not an independent proof of SystemVerilog frontend soundness.
- **Approver:** User, by the instruction above.
- **Approval date:** 2026-11-29 (Asia/Saigon).
