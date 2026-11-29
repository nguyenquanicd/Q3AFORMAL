# Q3AFORMAL Review Triage — 2026-11-29

## Scope

This report checks the supplied Q3A-01–Q3A-12 review against the current Q3AFORMAL source, focused reproductions, and the post-fix build. Historical build observations are not treated as current behavior unless they reproduce. No design RTL was modified. The AXI2TLUL example remains a live-input draft and has not been formally verified.

## Findings and disposition

| Issue | Disposition | Evidence / remaining work |
|---|---|---|
| Q3A-01 — `bind` monitor reads an output state port | Fixed in the current source. Both the top-level case and the child-instance register-output case now preserve the state target and allow an unrelated BMC query to complete with `BOUNDED_PASS`. | `prototype/tests/test_q3a_review_regressions.ps1` covers both cases, including a bound child monitor and a direct child-state output connection to a top-level output. Both passed on the post-fix source build recorded below. |
| Q3A-02 — `$bits(expr)'(value)` sizing cast | The direct `$bits(signal)` query works in the legacy profile. Integral size casts, including `$bits(signal)'(value)`, are now supported in the opt-in `Q3A-P0-R0.10` profile; they remain outside `Q3A-P0-R0.9.1` for compatibility. | Regression checks width resolution, T-IR width, and a source-replayed BMC witness in R0.10. The AXI2TLUL manifest still needs the new profile selected, and the bridge remains blocked earlier by asynchronous reset. |
| Q3A-03 — implication consequent starts with `##` | Reproduced and fixed. The parser now accepts a leading sequence delay in an implication consequent. | Regression checks `req |-> ##2 ack` with a replay-validated BMC counterexample, then proves `req |-> ##2 1'b1` with PDR and rechecks its certificate using `verify-pdr`. |
| Q3A-04 — single-statement `always_ff` | Not reproduced. Current source parses and lowers `always_ff @(posedge clk) q <= a;`. | Included in the accepted-construct probe results under `example/results/runs/q3a-tool-review-20261129/probes/accepted-constructs/`. |
| Q3A-05 — typed `parameter int` | Not reproduced. Current source parses and lowers `parameter int W` and `localparam int K` in the released profile. | `probes/ff_param.q3a` and accepted-construct probe results. |
| Q3A-06 — vague diagnostics for unsupported constructs | Partly reproduced and improved. The two-state product profile R0.10 now covers multiplication, all seven unary reductions, two-state case equality/inequality, arithmetic right shift and integral size casts. Constructs available only in development profiles remain explicitly profile-scoped. Recognized out-of-profile forms return `UNSUPPORTED` for `default clocking`, SVA `not`, unbounded consequent ranges, procedural immediate assertions, `case inside`, and legacy-profile use of the R0.10 operators. | `test_q3a_review_regressions.ps1` checks positive proof/lowering behavior, counterexample replay, and legacy-profile diagnostics. This is a qualified subset expansion, not full IEEE 1800 conformance. |
| Q3A-07 — inconsistent `UNSUPPORTED` vs error statuses | Improved for the recognized constructs above. A supported construct proceeds; a recognized out-of-profile construct returns `UNSUPPORTED`; malformed input remains `SETUP_ERROR`; an invalid elaborated design remains `ELABORATION_ERROR`. | The statuses intentionally remain distinct because they describe different failure causes. The focused regression checks `UNSUPPORTED` classification. Other unrecognized grammar gaps may still need dedicated diagnostics. |
| Q3A-08 — exit-code differences among commands | Documented; not normalized. `prove`/`prove-batch` keep their product exit-code contract. Legacy `--parse-project`, `--elaborate-project`, `properties`, and engine commands retain their historical command-specific codes to avoid breaking scripts. | User Guide §8 now distinguishes product commands from legacy commands and tells CI to use the product JSON `status` and `exit_code`. |
| Q3A-09 — no initial-reset assumption | The released R0.9.1/R0.10 product profiles still leave RTL initial state unconstrained and add no startup-reset assumption. The source tree has a narrower development-only `initial_reset` directive for asynchronous reset in the event-mask synthesis profile; it assumes reset asserted at frame zero and is not a general reset-policy field. | User Guide and Source Manager README document the development directive. The product-schema reset policy remains open; no reset is inferred implicitly. |
| Q3A-10 — no `.f` filelist reader | Open feature. Q3AFORMAL requires ordered manifest `source`, `include_dir`, and `define` entries and confines paths to the project root. | Supporting nested filelists, `+incdir`, `+define`, `-y`, `+libext`, ordering, and path confinement needs a separate scoped implementation and regression set. |
| Q3A-11 — documentation contradictions | Earlier corrections remain. This follow-up also clarifies the release-vs-development `initial_reset` boundary, BMC `BOUNDED_PASS` evidence, PDR bundle conclusions, R0.10 `>>>` support, and the current bundle layout. | `Q3AFORMAL_SPECIFICATION.md`, `q3aformal/prototype/source/bundle/README.md`, and `q3aformal/prototype/source/replay/README.md` now describe these scopes. |
| Q3A-12 — CLI usability | Partly fixed and clarified. `prove` now accepts `--timeout-ms`, `--cancel-file`, and `--run-record` anywhere after leading parameter overrides, including after engine options. Product `BOUNDED_PASS` remains exit code `1` because a bounded miss is not an unbounded proof. | Product CLI regression checks timeout after engine options. User Guide clarifies automatic bundles: product `prove` creates a default bundle only for a replayed witness; legacy `--bmc` does not. Event-mask profile errors now name the applicable `dev-*` commands. |

## Verification performed

The following focused regressions passed on the modified source. Core regressions were rerun on the final development-profile executable before installation; the installation was then checked with the review, product CLI, and SVA boundary suites:

- `test_q3a_review_regressions.ps1`: R0.10 integral size cast, packed multiplication, all seven reductions, case equality/inequality, arithmetic right shift, top-level and child-instance output-state bind, leading-delay BMC replay, leading-delay PDR certificate verification, and legacy/out-of-profile diagnostics.
- `test_product_prove_cli.ps1`: product statuses, engine errors, resource limits, and timeout placement after engine options.
- `test_product_sva_profile_boundaries.ps1`: 40 unsupported-profile cases across inline and standalone properties and all three engines.
- `test_gate_a_rejections.ps1`: all 38 intended negative vectors rejected; obsolete generic-`always` rejection was removed because recognized generic forms are product-supported.
- Selected default-profile `test_linux_cli.py` regressions passed for procedural `for`, enum state machines, package packed types, packed structs, automatic tasks, and legacy `always`/case forms.
- Selected opt-in development regressions passed for asynchronous reset, two-clock hierarchical event scheduling, unpacked memory, and four-state unknown detection.

Both `test_product_prove_cli.ps1` and `test_product_sva_profile_boundaries.ps1` passed on the final R0.10-capable development executable and again on the installed executable. Selected `test_linux_cli.py` regressions for baseline proof, asynchronous reset event edges, hierarchical two-clock events, and unpacked event memory passed on the final executable. Port-width mismatch cases still return `ELABORATION_ERROR`, and no implicit resizing was added.

## Build and installation record

The post-fix baseline executable and the development-profile executable are retained under `example/results/runs/q3a-tool-review-20261129/build/`.

- Installed path: `C:\HQuan\Tools\Q3AFORMAL-R17\prototype\bin\q3aformal-sourcecheck.exe`
- Installed build ID: `21defa184262b18f3e5db6d45dbe3f0e24ebc63bdb1ad910694ec8fe0cff17c2`
- Installed SHA-256: `117a177df2c99fdedd5db2b2f39d1796ee72fe83bf9751a505da896a69bdcbbb`
- Previous installed SHA-256: `2e492da735dae9bad142b63aaba58b86cd9499d1b95796799e2d3f4a6ac21b2f`
- Rollback copy: `example/results/runs/q3a-tool-review-20261129/build/final-development/rollback-before-install/q3aformal-sourcecheck.exe`
- Installation verification: installed binary `--version`, `test_q3a_review_regressions.ps1`, `test_product_prove_cli.ps1`, and `test_product_sva_profile_boundaries.ps1` passed.

## Remaining blockers before AXI2TLUL verification

The `$bits` parser blocker is closed for the tested form, but the live bridge has other frontend/model blockers, including asynchronous-reset event controls. The revised AXI2TLUL plan is still a draft awaiting sign-off. Tool readiness does not imply a bridge proof, and no SVA proof run is claimed here.

## Unsupported-structure audit requested on 2026-11-29

The quoted review describes the legacy `Q3A-P0-R0.9.1` product boundary, not every profile present in the current source tree. The new `Q3A-P0-R0.10` profile promotes selected two-state operators that the product SAT encoder and source replayer can both implement. The legacy profile remains unchanged, and both profiles keep exact-width connected ports.

| Review area | Current disposition |
|---|---|
| Clock/reset | R0.9.1/R0.10 product `prove` still requires the single positive-edge/synchronous-reset model. The separately built event-mask development profile has checked asynchronous-reset and two-clock hierarchy regressions, with `dev-*` commands and its own scheduling contract. General IEEE event-region scheduling is not established. |
| Processes | Product regressions already accept `always_ff`, complete `always_comb`, recognized `always @*`/`always @(*)`, and `always @(posedge clk)` forms. Latches, arbitrary event lists, and startup writes to normal RTL state remain outside the product model. |
| Types/subprograms/loops | Packed `typedef`, `enum`, `struct packed`, package packed types, automatic functions/tasks, and finite procedural `for` were reproduced on the default product `prove` path. Unpacked memory has a separate development profile. Union/interface/modport/class support is not established; non-automatic subprograms remain rejected. |
| Operators | R0.10 adds `*`, unary reductions, two-state `===`/`!==`, `>>>`, and integral size casts with SAT/replay evidence. `$bits` and `$signed` are available in the existing frontend. Runtime `/`, `%`, and `**` are not supported in the two-state product proof profile; division/remainder exist in the separate four-state development profile. |
| X/Z and width | R0.10 remains two-state. The four-state development profile passed an X-detection regression through its separate commands. Connected module ports must still match exactly; width extension/truncation at a port remains rejected by design and by the owner-approved rule. |

The unsupported list mixed real product limits with features already supported in the current source. The remaining product work is not just a parser switch: integrating asynchronous/multi-clock semantics into the ordinary product `prove` contract, runtime division/remainder in the two-state SAT/replay pipeline, generic memory support, and the absent union/interface family still require implementation/evidence. Automatic packed subprograms and finite loops are already proof-qualified in the existing product path. The current AXI2TLUL source snapshot is not ready for ordinary product proof because its asynchronous-reset event controls are rejected by the selected single-clock profile; switching to a development event profile requires a corresponding verification-source/layout adaptation, since that profile does not accept standalone property declarations or `bind`.

## Verification rerun for the unsupported-structure request

The review-specific and full frontend regressions were rerun on a clean build from the current repository source with all development profiles enabled. The source build was retained at `example/results/runs/q3a-tool-review-20261129/build/current-source-all-profiles/`.

- Build ID: `21defa184262b18f3e5db6d45dbe3f0e24ebc63bdb1ad910694ec8fe0cff17c2`.
- SHA-256: `72f2bbd8f3651599b858616b567454e98dcc515a125229adb6389a97a2c43d39`.
- `test_q3a_review_regressions.ps1`: passed against that build, including R0.10 arithmetic/reduction/cast operators, BMC witness replay, leading-delay SVA, independent PDR certificate checking, and explicit `UNSUPPORTED` diagnostics.
- `test_linux_cli.py`: full suite passed against that build with the independent proof checker. On Windows, the test's temporary-directory prefix was changed in-memory to ASCII because the existing `q3a-unix-Đồng-` prefix cannot be converted by the Windows filesystem path implementation; the repository test file itself was not changed for that workaround.
- Two stale test expectations were corrected in the repository: the event-mask profile test now checks the current command-specific error text, and the `$bits(signal)'(value)` proof explicitly selects R0.10, where that syntax is supported.

This does not mean every construct in the quoted list is now supported by the ordinary product `prove` command. Packed `typedef`/`enum`/`struct`, packages, automatic functions/tasks, finite procedural loops, and the R0.10 operators have source and proof/replay coverage in their documented profiles. Asynchronous reset, multiple clocks, selected generic event processes, unpacked memories, and four-state X/Z semantics remain profile-scoped to development commands. Runtime `/` and `%` in the two-state product, general runtime `**`, union/interface/modport, and general event-region simulation remain unsupported. Port connections continue to require exact widths. No design RTL or installed laptop executable was changed by this rerun.

## Follow-up validation of the six-item documentation/code review

The six reported inconsistencies were rechecked against the current specification, bundle/replay documentation, lowering source, and a new focused regression. The reset-policy boundary, bounded-pass evidence scope, PDR verdict description, R0.10 `>>>` scope, and actual bundle directory layout are now stated consistently. For Q3A-01, the nested flattening path now keeps a child sequential output in a private state signal and models the parent port connection as a combinational equation; this avoids making a parent output port the next-state target.

- Build: `example/results/runs/child-instance-bind-repro-20261129/build/q3aformal-sourcecheck.exe`.
- Build ID: `2c01b823654d674c139d53408d5d30500fbf4758a5946b02f7d8f36b49d8e448`.
- SHA-256: `8e65186b3827cf3461598f232dbb2595b05b7e3e0ade69ac799da003bd0690f1`.
- `test_q3a_review_regressions.ps1`: passed, including the new bound child-register-output reproduction and unrelated `BOUNDED_PASS` query.
- The updated binary is a repository validation build only. It was not installed over `Q3AFORMAL-R17` and does not change the installation record above.
