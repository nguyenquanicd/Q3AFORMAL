# Q3AFORMAL incremental bounded model checking

Approved scope on 2026-12-03 covers milestones 1 and 2. The product continues to run standalone using its native solver and frontend. Secure Ibex is a verification fixture.

## Milestone 1 — Pin the baseline

- Preserve startup reset with `reset … cycles N`, including frame-zero initial values, assertion and cover witnesses, and bundle verification from eight transitions onward.
- Use the frozen Secure Ibex project with original assertions, `FPV_ON=1`, `ResetAll=0`, and the four-state development profile. The archived five-transition run recorded 107 outcomes. Record build ID, fixture, parameter overrides, property inventory, bounds, and results for fresh runs.
- Rerun Q3A-05 as the original event-mask `a_pwm` nine-transition check. Record the result and stop reason under a 120-second timeout and 1,024 MiB request. A timeout or memory stop leaves the issue open.

## Milestone 2 — Extend bounded queries incrementally

- Add an opt-in bounded sweep to the product CLI. Reuse one lowered transition model, one Boolean satisfiability (SAT) clause store, and the signal mappings already encoded. Encode frame zero once, then append one transition and one sample frame per step. Preserve the one-shot proof and bundle format.
- Keep frame-local environment assumptions permanent. Reject temporal assumptions in this first sweep until delayed obligations can be appended with verified boundary semantics. Use the existing finite assertion and cover lowering to evaluate each bound.
- Keep the property goal temporary at every bound. Revisit open temporal attempts and skip any closed attempt already shown unsatisfiable. Extending the window adds constraints to the retained prefix, so the earlier result remains valid for each closed attempt. A base-only satisfiability query may reuse learned clauses. A property query must isolate any learned consequences that depend on its temporary goal. Rebuild transient solver search data as needed.
- Compare against the one-shot command at matched bounds. Route a potential hit through the canonical one-shot path for replay and a normal evidence bundle. A bounded miss describes only the reported window. Leave the existing induction and property-directed reachability commands available for unbounded proof.
- Qualify ordinary assertions, covers, assumptions, finite temporal boundaries, startup reset, and a subsequent bound with no stale goal. Compare clause and frame growth and record timing and memory when measured. Preserve correctness before claiming runtime improvement.

## Acceptance evidence

| Area | Evidence required |
| --- | --- |
| Build and standalone runtime | Build with the existing C++17 toolchain and run the resulting executable directly. |
| Incremental encoding | Query successive bounds, confirm that each frame is added once, and compare outcomes with one-shot runs. Include a test that adjacent goals can differ. |
| Startup reset | Confirm the earlier bounded miss, replay the first assertion and cover witnesses, and verify both canonical bundles. |
| Secure Ibex | Rebuild the whole-core model with original assertions and run representative assertion, failure, and cover checks against the archived baseline. Record separately any full 107-property rerun. |
| Q3A-05 | Run the exact nine-transition development query and record actual status, resource stop, and availability of a replayed witness. |
| Scope | Four-state and event-mask baselines verify existing execution paths. Incremental product BMC, induction, and property-directed reachability have distinct qualification records. |

`BMC` means bounded model checking, `SAT` means Boolean satisfiability, `CLI` means command-line interface, and `FPV` means formal property verification.


## Reproduce on Windows

Run from the repository root. Build with the native C++17 compiler and enable the development event-mask and four-state profiles for the regression executable. Use the same build for every comparison. Store generated models, traces, logs, and bundles in the ignored build directory.

```powershell
$q3a = (Resolve-Path .\q3aformal\build\incremental-bmc-final\q3aformal-sourcecheck.exe).Path
$reset = '.\q3aformal\build\review-reset-bundle\reset.q3a'
$ibex = '.\q3aformal\build\full-cli-regression-final\writeback-resetall-fixture-check\writeback-resetall-reset0.q3a'
$timer = '.\q3aformal\prototype\tests\recheck-q3a04\channel-compact-v6.q3a'
$evidence = (New-Item -ItemType Directory -Force .\q3aformal\build\incremental-bmc-manual).FullName

& $q3a prove $reset --engine bmc --property a_fail --frames 7
& $q3a bmc-sweep $reset --property a_fail --frames 8 --bundle-dir "$evidence\startup-fail"
& $q3a bmc-sweep $reset --property c_reach --frames 8 --bundle-dir "$evidence\startup-cover"
& $q3a --verify-bundle "$evidence\startup-fail" --require-source-model
& $q3a --verify-bundle "$evidence\startup-cover" --require-source-model

& $q3a dev-lower-four-state $ibex > "$evidence\secure-ibex-model.json"
& $q3a dev-prove-four-state $ibex --property dut.if_stage_i.IbexInstrAddrUnknown `
    --evidence-dir "$evidence\secure-ibex-witness" --steps 5 `
    --assume-binary-async-reset --save-witness --timeout-ms 300000 --memory-mib 4096
& $q3a dev-verify-four-state $ibex --property dut.if_stage_i.IbexInstrAddrUnknown `
    --evidence-dir "$evidence\secure-ibex-witness" --steps 5 `
    --assume-binary-async-reset --timeout-ms 300000 --memory-mib 4096

& $q3a dev-check-events $timer --property a_pwm --frames 9 `
    --output-dir "$evidence\q3a05" --timeout-ms 120000 --memory-mib 1024
```

The pinned Secure Ibex manifest SHA-256 digest is `704466d92f9e850237c6a11786222bb0ef2acd13b85b1803f4596dabe50d57fb`. The manifest enables `FPV_ON=1` and selects `ResetAll=0`. The local fixtures above are required to run these commands. For another project, use its product-profile manifest with `bmc-sweep`.



## Qualification results

The final Windows x64 build used GNU C++ 16.2.0 in C++17 mode. Build ID `d479a763f713e895b04a32821a26c3b8e213e89aa994dd0ef45455e096d428c2` and executable SHA-256 `59204cd67ef5a22ea7f3b367bf8e706c527054b2eb86639c05584f120845609c` identify the exact candidate. The candidate ran directly with only Windows system directories in `PATH`. Its runtime imports are Windows system libraries, and its verification engines and checker are built in.

| Check | Result |
| --- | --- |
| Incremental BMC parity | Nine sweeps matched 48 one-shot queries at corresponding bounds, including same-sample assumptions, a contradiction after the initial frame, and fixed and ranged temporal goals. All six emitted witness bundles replayed and passed source-backed verification. The default legacy product profile also passed. Nonlocal temporal assumptions, an unknown property, and an out-of-range bound were rejected with input diagnostics. |
| Startup reset | `a_fail` returned `BOUNDED_PASS` through 7 transitions and first returned `BOUNDED_FAIL` at 8. `c_reach` returned `BOUNDED_COVER_MISS` through 7 and first returned `COVERED` at 8. Both bundle verifiers replayed frame 8 in a 9-frame trace. The native Windows debugger loaded the assertion bundle. |
| Existing proof engines | Both k-induction and property-directed reachability (PDR) returned `PROVEN` for `a_safe` on the startup-reset fixture. The induction base and step artifacts and the separate PDR certificate passed revalidation. |
| Encoded formula growth | At 10 transitions on startup-reset `a_safe`, the final sweep retained 4,561 clauses before the current goal, versus 10,636 in the earlier sweep that remade closed goals. The counts cover this fixture and this encoding change. |
| Secure Ibex whole-core model | The elaborated model with the original properties enabled is byte-identical to the pre-change model. It contains 1,091 signals and 113 property entries. Its serialized SHA-256 digest is `ac1171929ed3d89acfefae2292a73fa0dd8c6cfd4f56d82c5761a41f28b43e05`. |

The four representative Secure Ibex checks below were rerun at five transitions with binary asynchronous resets. The outcomes match the archived 107-property qualification, and the candidate proof queries match their pre-optimization counterparts. The archived qualification recorded 98 bounded passes, five counterexamples, and four covers.

| Secure Ibex property | Candidate result | Revalidation |
| --- | --- | --- |
| `dut.cs_registers_i.u_dcsr_csr.IbexCSREnValid` | `BOUNDED_PASS` | `REVALIDATED` |
| `dut.if_stage_i.IbexInstrAddrUnknown` | `COUNTEREXAMPLE` | Counterexample replayed |
| `c_symbolic_instruction_response` | `COVERED` | Cover replayed |
| `dut.if_stage_i.gen_dummy_instr.dummy_instr_i.lfsr_i.NextStateCheck_A` | `BOUNDED_PASS` | `REVALIDATED` |

The fresh runs cover these four properties. The archived sweep remains the evidence for the full 107-property run. Secure Ibex ran in the separate four-state development engine. The product command `bmc-sweep` uses the two-state profiles and accepts same-sample assumptions. Use the existing one-shot bounded check for temporal assumptions.

The local build and qualification artifacts are under `q3aformal/build/incremental-bmc-final/`. The main suite records commands, outcomes and timings in `evidence/results.jsonl` and stores the source-backed bundles alongside it.


### Q3A-05

The final build reran `a_pwm` for nine transitions using the pinned `compact-v6` manifest, with a 120-second timeout and a 1,024 MiB requested memory limit. The process exited after 25.641 seconds with `RESOURCE_LIMIT`, at `bounded_search`, reason `memory_budget`. Windows had 569,651,200 bytes of available physical memory at startup. The tool reserved 142,412,800 bytes for the host and stopped when available physical memory fell to 142,184,448 bytes. Peak resident memory for the process was 98,504,704 bytes. The search produced no verdict or replayable witness. Q3A-05 remains open.

The exact command and outcome are in `q3aformal/build/incremental-bmc-final/evidence-q3a05-resumed/results.jsonl`. The engine's memory diagnostic is in `q3a05-exact.stderr` in the same directory.

Build d5ec8403138d59367d19f8cd081ce6a1a97b99e09f2f2d14f44ae558880c05eb reran the same nine-transition `a_pwm` query using the pinned `compact-v6` manifest. The effective cap was 1,024 MiB, and Windows had 3,735,429,120 physical bytes available at startup. The run timed out after 120.056 seconds in bounded search, with peak resident memory of 113,868,800 bytes. Encoding took about 12 milliseconds. This rerun isolates the search deadline from the previous host-memory stop. The case remains open and has no verified verdict. Local logs are under `q3aformal/build/can-unrestricted-cover-seed/q3a05-20261203-195350/`.

#### Nine-transition PWM case resolved

Event-window diagnostics now time feasibility, the property query, and pending boundary obligations separately. The exact original manifest took 7.536 milliseconds for feasibility and reached the five-second diagnostic limit while solving the property. The compact-v7 and compact-v8 variants both reached the separate 12-second property query limits. Testing each candidate frame as a temporary unit constraint was also insufficient. On the compact-v6 formula all ten such probes reached their deterministic allowance. The unit-probe experiment was discarded.

With compact frame aliasing, the encoder had discarded the frame's gate tables before compiling the property. The RTL PWM and the scalar assertion then instantiated equivalent but distinct 32-bit comparison cones. The development event checker now encodes a selected same-sample assertion before it releases the frame's tables, retaining just the resulting predicate literal per frame. Product evidence encoding keeps its original defaults and order.

Build 077f2f74351de7414f63ffbc33fb537408a95f4aa4e1dc5f514f0ededb50628e returned BOUNDED_COMPLETE for the unchanged compact-v6 manifest and nine transitions. Feasibility took 6.351 milliseconds, the property query 246.062 milliseconds and peak resident memory was 15,478,784 bytes. A separate proof harness checked the same bounded obligation. The base formula was satisfiable, and an independent checker accepted all 40 proof records for the 74,647-clause violation formula. A test copy with the assertion deliberately negated returned FAIL and its witness was revalidated by the preceding executable.

The same build passed 84 event comparisons, 40 replays, both 22-case input-pattern suites, and source-backed checks of the startup assertion, cover, induction bundle and PDR certificate. The Q3A-05 evidence is local under `q3aformal/build/can-frame-query-sharing/` and addresses the pinned bounded workload.

The compact-v6 cone and the compact-v7/v8 full-model controls also returned BOUNDED_COMPLETE, with property-query times of 132.030, 320.219, and 331.349 milliseconds, respectively. The raw checked CNF and proof SHA-256 digests are 97c9f447cc72fb944dd5ab2ea994ea2492b5b82d76cd3aba796231f4cbe6f6ef and a0a9c1591db5da8485046b49782bd286f890981c9fc636f518e55ba5a278ac7d.

### Current Windows requalification

The Windows candidate with packed liveness and lexical assertion binding (executable SHA-256 `e13773e386f1723e77177a34ea56b4474eda8dadbd6e8c3dc4ce3a3c51de576c`) returned `BOUNDED_COMPLETE` twice for `a_pwm` at nine transitions with the original `compact-v6` manifest, 120-second timeout and 1,024 MiB cap. The manifest SHA-256 was `27e529937db4a007abecd819ad969f641dd2b980cd6b1d08add15b0328986ff9`, and the model digest was `f7fe0c9c324da85602cd4b8ee967975a0e0c8d2e05e32fc7ad9e730083fc10b9`. Both original source files and the manifest matched their hashes after the runs. The recorded rerun spent 66.342 ms in property search and peaked at 27,410,432 resident bytes. The CLI bounded status uses exit code 1. The result covers the nine-transition window. The rerun emitted no witness or new certificate. The independent proof check for the earlier build is recorded above.

The installed combined Windows development build `5be477c7f9ebbf6a027a096165912d3101ccb802c61d335edbbdc6cc943e01e6` repeated `BOUNDED_COMPLETE` on the frozen `a_pwm` query at nine transitions. It regenerated the same `model_input_sha256`, used the configured 1,024 MiB cap, and peaked at 26,976,256 resident bytes. All three original file hashes matched. This finite result records no witness or unbounded proof.
