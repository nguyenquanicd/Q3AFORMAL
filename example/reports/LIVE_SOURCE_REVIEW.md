# AXI2TLUL Bridge — Live Source Review / Rà soát đầu vào live

**Review status:** Draft for user review  
**Purpose:** Reconcile the approved G0 verification plan with the selected live RTL and specification before authoring the refreshed SVA set.  
**Scope:** Input review only. No RTL was modified.

## 1. Inputs and synchronization evidence

| Input | Selected source | Working copy |
|---|---|---|
| RTL | `C:\HQuan\102_MyGithub\VLSIT_OPEN_IP_CORE\008_AXI2TLUL_Bridge\rtl` | `../design/rtl/` |
| Specification | `C:\HQuan\102_MyGithub\VLSIT_OPEN_IP_CORE\008_AXI2TLUL_Bridge\spec\AXI2TLUL_Bridge_Design_Specification.md` | `../design/AXI2TLUL_Bridge_Design_Specification.md` |

The synchronization record reports 10 RTL files checked and all 10 SHA-256 hashes matching. It records the refreshed specification hash as `e7331a1045aa71fd711e31290c7936332309d58c51f4e5ceb2bfe1a06ba7e52b`. The original G0-approved inputs and evidence remain in `../archive/g0-approved-20261129/`.

## 2. Plan-impacting changes

| Topic | Live specification / RTL | Required verification-plan update |
|---|---|---|
| Priority arbitration limit | `PARA_ARB_LIMIT` is a new parameter. `REQ-FUNC-021` and `DEC-023` define bounded service for the non-preferred direction when a positive limit is used. `CFG-RDLIM` uses read priority with limit 3; `CFG-WRLIM` uses write priority with limit 2. RTL includes the limit counter and forces the opposite direction after the configured number of preferred-direction tie grants. | Keep round-robin checking separate. Add bounded-priority assertion and cover goals for both priority directions, including exact boundary behavior and counter reset after the non-preferred grant. Limit 0 must not be claimed starvation-free. |
| Read error payload | `REQ-ERR-001` requires `RDATA=0` for a read response with `d_error=1`. `DEC-022` extends zeroing to wrong-opcode and illegal-burst read errors. RTL's read response path selects zero when its error flag is set. | Replace the G0 plan's “preserve d_data on read error” expectation. Check SLVERR, zero RDATA, and unchanged beat/RLAST behavior for each affected read-error class. |
| `$bits` support | The installed Q3AFORMAL build now supports the packed-signal `$bits(...)` sized-cast form used by the RTL. Focused PDR and proof-checker regressions passed at widths 3 and 5. | Remove the obsolete `$bits` blocker from current status. Keep the regression evidence as tool evidence, not DUT proof. |
| Asynchronous reset event list | The regular source-check/PDR path still rejects the RTL's asynchronous reset event list before DUT property elaboration. A development event-mask path exists, but prior generated wrappers were for G0 and failed on stale/unsupported connection syntax. | Rebuild any wrapper from the live module interface and validate the live project path before counting a DUT proof. Record baseline and development-profile results separately. |
| Open assumptions | ASM-002, ASM-004, and ASM-006–017 remain marked “Needs confirmation” in the specification. Some normative requirements now define behavior that overlaps those assumptions, including orphan response handling and arbitration modes. | Preserve the ledger status and identify normative requirements that control each property. Do not silently close an assumption in the user's specification. Keep assumptions that materially constrain the environment visible for sign-off. |

## 3. Review findings and risks

1. **G0 sign-off does not cover the live input set.** The approved plan, SVA, and inventory refer to the archived snapshot. The user selected the live worktree, so the refreshed plan must be reviewed and approved before its changed properties are treated as authorized verification scope.
2. **The arbiter needs two distinct proof objectives.** Round-robin alternation is not the same property as bounded service in priority modes. The latter must be checked at limits 3 and 2 (or at other explicitly selected values), with continuous eligibility and a ready A register as stated preconditions.
3. **Error-data expectations changed materially.** The previous plan expected device data to pass through on a read `d_error`; the live contract requires zero data. A counterexample under the old oracle would be a plan/spec mismatch, not evidence of an RTL defect.
4. **Tool readiness is improved but DUT readiness is not established.** `$bits` regression evidence does not mean the bridge was parsed or proved. The regular path's asynchronous-reset limitation remains, and the development event-mask profile needs a fresh live-source integration check.
5. **The current SVA artifacts are G0 artifacts.** They must be reconciled against the live requirements and updated only after the refreshed plan receives sign-off. Existing runs and archived artifacts are retained for audit.

## 4. Proposed disposition

- Use the live specification and the 10-file live RTL snapshot as the active inputs.
- Revise the formal plan to a live-input draft, adding `F-ARB-002` for positive `PARA_ARB_LIMIT` and correcting read-error data expectations.
- Keep the previous G0 plan and evidence archived; do not overwrite their historical meaning.
- After user approval, regenerate the SVA/inventory and validate a wrapper against the exact live top-level interface before launching DUT proof runs.

## 5. Evidence references

- Synchronization record: `LIVE_INPUT_SYNC_RECORD.json`
- G0 archive manifest: `../archive/g0-approved-20261129/G0_ARCHIVE_MANIFEST.md`
- `$bits` tool regression/install record: `../results/runs/run-rtl-formal-bits-support-20261129-120300/install-record.json`
- Current tool issue log: `Q3AFORMAL_TOOL_ISSUES.md`§r§n