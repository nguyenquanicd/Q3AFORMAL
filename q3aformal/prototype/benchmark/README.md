# Q3AFormal Phase 0 Benchmark Runner

`run_phase0_benchmarks.ps1` is a sequential Windows PowerShell 7 runner for a reviewed Phase 0 job manifest. It records raw elapsed time, peak working set, process exit code, Q3A formal status when present, exact listed input hashes, tool hashes, stdout/stderr, and a host/build profile. It does not decide whether a runtime or memory result is acceptable.

## Prepare and run

The owner approved the B-01 through B-05 matrix on 2026-11-21. Use [the approved manifest](phase0-jobs.approved.json) to reproduce the configuration and see [the benchmark report](../../evidence/benchmark/benchmark-report.md) for the measured build and results. Review changes to jobs, host or numeric limits before starting a new official measurement.

Create a new JSON file inside the Q3AFormal repository using this schema:

```json
{
  "schema": "Q3AFORMAL_PHASE0_BENCHMARK_JOBS_1",
  "host_profile_override": {
    "installed_memory_label": "16 GB",
    "source": "User-reported, 2026-11-20"
  },
  "jobs": [
    {
      "id": "B-XX",
      "executable": "prototype/bin/q3aformal-sourcecheck.exe",
      "working_directory": ".",
      "arguments": ["--bmc", "path/to/reviewed-project.q3a", "--property", "reviewed_property", "--frames", "N"],
      "input_files": ["path/to/reviewed-project.q3a", "path/to/reviewed-design.sv"],
      "expected_formal_status": "COVERED",
      "expected_exit_code": 0,
      "expected_diagnostic_regex": "optional source-located diagnostic text",
      "timeout_seconds": 0
    }
  ]
}
```

Paths for `executable`, `working_directory`, and `input_files` are resolved relative to the jobs JSON file and must remain within this repository. CLI arguments are passed as separate arguments and relative CLI paths are interpreted from `working_directory`; keep any paths embedded in those arguments inside the repository as well. List every RTL/VHDL source and project manifest that defines the job in `input_files`; each is SHA-256 hashed before execution. If Windows cannot report installed memory, `host_profile_override` records a user-reported label together with its provenance; the runner will not convert `GB` to bytes. Arguments may use `{JOB_OUTPUT_DIR}` for an isolated artifact folder under each run's output directory; such jobs must use the repository root as their working directory. `timeout_seconds: 0` means no process timeout; use an approved positive value for a bounded measurement. Leave expected fields out only for diagnostic runs; those are marked `UNASSESSED`.

After approval and the numeric-limit freeze, run the approved manifest once per measurement, choosing a new output directory for every run:

```powershell
.\prototype\benchmark\run_phase0_benchmarks.ps1 `
  -JobsPath .\prototype\benchmark\phase0-jobs.approved.json `
  -OutputDirectory evidence\benchmark\runs\run-YYYYMMDD-HHMMSS `
  -RequireCompleteHostProfile
```

The runner refuses to reuse an existing output directory and rejects resolved executable, working-directory, input, or output paths outside the repository. It does not inspect arbitrary path-bearing CLI arguments. Jobs run sequentially. Each job writes `<id>.stdout.txt` and `<id>.stderr.txt` and gets an isolated `<id>-artifacts/` folder; the run also produces `measurements.csv` and `environment.json`. `peak_working_set_bytes` is the maximum working set observed by the runner or reported by Windows for the Q3A process. It is not total system memory and does not include unrelated child processes.

Revalidate a current build's run of the approved manifest after measurement.

```powershell
.\prototype\benchmark\verify_phase0_compatibility.ps1 -RunDirectory evidence\benchmark\runs\run-YYYYMMDD-HHMMSS
```

The verifier compares the executable and workload digests, checks the input hashes from the accepted Gate B run, applies the approved thresholds, and reopens the four source-backed bundles. It writes threshold and bundle verdict tables in the run directory.

## Evidence limits

- `measurement_verdict` is `EXPECTED`, `MISMATCH`, `TIMEOUT`, `ENGINE_ERROR`, or `UNASSESSED`; it compares only the optional expected process exit code, formal status, and diagnostic regular expression supplied in the reviewed manifest.
- `formal_status` is read from recognized Q3A status lines. `NO_FORMAL_STATUS` means no recognized line was emitted; inspect the saved logs and do not infer proof from an exit code.
- `environment.json` captures Windows build, CPU model/core counts, installed memory, OS-visible physical memory, the Q3A executable hash, jobs-manifest hash, and metadata from `prototype/bin/q3a_build_info.hpp` when present. Installed memory comes only from the Windows `GetPhysicallyInstalledSystemMemory` API; `Win32_ComputerSystem.TotalPhysicalMemory` is recorded separately as OS-visible physical memory and is never relabeled as installed RAM. When the installed-memory API is unavailable, a user-reported override is retained with its source and no byte conversion. `host_profile_status` must be `CAPTURED`, `CAPTURED_WITH_FALLBACK`, or `CAPTURED_WITH_USER_OVERRIDE` before treating a run as a complete benchmark record; `INCOMPLETE` output is diagnostic only. The build-info header is not cryptographically embedded in the executable; perform and record a clean build before measurements.
- No numeric pass/fail threshold is applied by this runner. T029/T030 require approved jobs, host, limits, actual measurements, and a reviewed result report.
- This runner does not add independent semantic coverage, solver soundness evidence, proof-checker validation, or replay coverage. Those remain separate Phase 0 gaps.

## Windows runtime audit

Build both executables from source and run the audit with the GNU `objdump.exe` from the same toolchain.

```powershell
.\prototype\source\source_manager\build.ps1 -Compiler '<path-to-g++.exe>'
.\prototype\checker\build.ps1 -Compiler '<path-to-g++.exe>'
.\prototype\benchmark\audit_windows_runtime.ps1 -Objdump '<path-to-objdump.exe>' -Output '.\windows-runtime.json'
```

The audit records both executable digests, checks the direct Portable Executable imports against an explicit Windows allowlist, and rejects delay imports. It copies the executables into a fresh directory and uses a process-local `PATH` containing only Windows directories. It then runs Property Directed Reachability, rechecks the invariant certificate, and exercises standalone Deletion Resolution Asymmetric Tautology proof creation and checking. The build and audit tools are development dependencies.

## Product regression

Run the repository suite inventory with executables whose hashes match the verified Windows package.

```powershell
.\prototype\benchmark\run_product_regression.ps1 -Archive dist/q3aformal-phase1-windows-x64-product-candidate.zip -OutputDirectory evidence\release\product-regression-run-YYYYMMDD
```

To preserve the repository's installed executable, first stage the archive into an unused directory under `evidence`. The stage includes the exact executable pair, regression scripts and archived fixtures.

```powershell
$archive = (Resolve-Path 'dist/q3aformal-windows-x64-development-preview-r6.zip').Path
python prototype/benchmark/stage_product_regression.py --archive $archive --build-header evidence/r6/build/q3a_build_info.hpp --stage evidence/r6/stage --record evidence/r6/staged-regression-input.json
& ./evidence/r6/stage/prototype/benchmark/run_product_regression.ps1 -Archive $archive -OutputDirectory (Join-Path (Get-Location) 'evidence/r6/regression')
```

The runner executes suites sequentially, saves separate standard output and standard error for each suite, and checks the two packaged binary identities after every suite. Component harnesses that build temporary test executables and archived evidence checks are part of the same suite inventory. Pass `-Suite name1,name2` for a targeted retry and use a fresh output directory. The runner configures native output decoding as UTF-8.

Resume an interrupted regression by repeating its command with `-Resume` and the same archive, output directory, suite selection and watchdog. The runner checks the recorded package, executable and script identities. It retains completed suite rows and output, and moves incomplete artifacts aside before rerunning that suite. Resume requires `run-identity.json` from the original invocation. The regression watchdog does not change the approved native benchmark limits.

When a suite has a completed nonpassing result, repeat only that suite with `-Suite` and a fresh output directory after diagnosing its failure. Pass the original directory as `--regression` and each same-build attempt as `--regression-retry` to `audit_release_evidence.py`. The audit preserves every verdict and watchdog. It uses a later pass only when the package, binaries, runner, and test script match.

## Windows GUI workload preflight

For the planned Windows GUI qualification, check that the candidate executable matches the package payload and that it can reopen the frozen source-backed witness. Then recheck the indexed samples for the real witness and the synthetic stress trace.

```powershell
python prototype/benchmark/preflight_native_debug_workloads.py --archive <candidate.zip> --executable prototype/bin/q3aformal-sourcecheck.exe --output <new-preflight.json>
```

The preflight uses the source, trace, and workload digests recorded with the OD-07 proposal. It records the exact candidate hash and selected values for every case. The synthetic trace exercises viewport reads only. GUI latency and working-set qualification use a separate capture after the OD-07 limits are approved.

`compare_phase1_debug_limits.py` checks a visible Win32 capture against the approved OD-07 record and the candidate preflight. Pass `--limits`, `--preflight`, `--capture`, and `--output`. The approved record preserves the frozen proposal, identifies its digest, and records the approval reference and timestamp. A capture retains all three repetitions of each workload, with ordered frame values, cold and cached viewport timings, and process-tree working-set samples. The comparison rejects missing repetitions, mismatched values, or a capture taken before approval. It reports any exceeded limit per repetition.

`run_phase1_debug_capture.py` requires the approved OD-07 record, a candidate with the Win32 workload collector, and that candidate's preflight. Pass `--limits`, `--archive`, `--executable`, `--preflight`, and `--output`. It runs each repetition in a fresh process, records the native paint observations and process-tree memory samples, and applies the approved limits. An interrupted run retains partial observations and the error without producing an acceptance verdict. The collector's untimed mode is used for functional checks before numeric approval.

## Run compatibility cases on an extracted candidate

Pass `-ExecutablePath` to `run_phase0_benchmarks.ps1` to run the frozen Phase 0 or Phase 1 block workload on a Q3AFormal executable extracted inside the repository. The runner keeps the original workload manifest and records the selected binary's hash and reported build identity. Pass the same path to `verify_phase0_compatibility.ps1` or `verify_phase1_block_pilot.ps1` to reopen the resulting evidence. Pass it to `compare_phase1_block_limits.ps1` when checking the approved Phase 1 limits.

## Runner regression

Run `prototype/tests/test_benchmark_runner_memory_profile.ps1` to execute a short, isolated syntax/lowering smoke job and check the produced `environment.json`. The regression requires installed RAM to come from `GetPhysicallyInstalledSystemMemory` or from the explicitly sourced user override; it verifies that the OS-visible physical-memory field stays separate. Temporary manifests and run outputs are removed after the check.

## Phase 2 subsystem functional preflight

The first subsystem fixture is a four-stage, eight-bit hierarchical transport with a separately encoded implementation. The source and plans are hash-identified in the qualification record.

| Workload | Expected functional result |
| --- | --- |
| Monolithic | A one-step induction proof of `p_subsystem` and source-required bundle revalidation |
| Composed | Nine checked obligations for four stage guarantees and the same top property on the same source model |
| Sequential batch | Four stage proofs, each checked again on resume with one worker |
| Parallel batch | The same four proofs in plan order, checked again on resume with two workers |
| Encoded implementation | Output and state correspondence certificates in the matched-initial scope |

This preflight validates the workloads and evidence paths. It sets no performance verdict. A separate capture requires numeric thresholds for wall time and sampled peak process-tree working set. Memory and multi-clock workloads are tracked with the corresponding language-profile decisions. [Preflight script](preflight_phase2_subsystem.ps1) · [Input hashes and verdicts](../../evidence/r-p2-subsystem-workload/qualification.json)

### Approved subsystem measurements

The frozen workload file binds the executable command forms, seven fixture hashes, and the common transport model. The limit proposal requires three repetitions per workload. It sets 30 seconds per run and a sampled peak working-set cap of 512 MiB, with 768 MiB for parallel batch. These are proposed limits for the five transport workloads. The memory and multi-clock scopes remain separate additions to Phase 2. [Frozen cases](phase2-subsystem-workloads.json) · [Limit proposal](phase2-subsystem-limits.proposed.json)

The collector requires an approval record with the exact proposed thresholds, its SHA-256 digest, an approval reference and a dated approval timestamp. It checks the host and requires a functional preflight on the same executable and inputs. Wall time covers process launch through exit. The Windows sampler tracks current working set across the live process tree. Verification runs after the timed command and checks the proof or witness against the source. The collector preserves raw streams, timestamps, samples, and proof and verifier hashes. The audit mode recomputes the verdict and reruns source revalidation for each passing repeat. The verifier writes temporary audit logs and leaves the captured transcripts intact. The harness regression rejects a corrupt proof even when the stored artifact hashes have been refreshed.

```powershell
python prototype/benchmark/run_phase2_subsystem_benchmark.py capture --limits <approved.json> --preflight <qualification.json> --executable <q3aformal-sourcecheck.exe> --capture-dir <new-directory> --installed-memory-label '16 GB'
python prototype/benchmark/run_phase2_subsystem_benchmark.py audit --limits <approved.json> --preflight <qualification.json> --executable <q3aformal-sourcecheck.exe> --capture-dir <capture-directory>
```

The harness qualification runs native sampling and timeout probes on a disposable process, and verifies product evidence outside measurement mode. Its threshold tests keep artificial metric values in memory. [Collector](run_phase2_subsystem_benchmark.py) · [Harness test](test_phase2_subsystem_benchmark.py) · [Harness qualification](../../evidence/r-p2-bench-qa/qualification.json)

## Secure Ibex four-state property sweep

Use the unchanged Ibex sources and the `FPV_ON=1` four-state project referenced by the [compatibility review](../../docs/Q3AFORMAL_REVIEW_AND_OPTIMIZATION.md#systemverilog-compatibility-and-real-design-qualification). The harness must instantiate the original core as `dut`. Use the source executable and standalone checker from the same development build.

For parameter-matrix runs, use [`ibex-symbolic-bus-matrix-wrapper.sv`](fixtures/ibex-symbolic-bus-matrix-wrapper.sv). Its `ibex_core` instance forwards `RV32M`, `RV32B`, `WritebackStage`, `ResetAll`, `BranchPredictor`, and `ICache`; add `ibex_icache.sv` to the project when `ICache=1`. The older `core_dummy_wrapper.sv` declares `ICache` and `BranchPredictor` but does not pass them to `ibex_core`, so it must not be used to claim those configurations were tested. The matrix wrapper's SHA-256 is `1a0378fa1492f7bb9ab19e60d6ae6a5c17e5d8b088d290c4e87564e8f401f73b`.

For an all-property run with `ICache=1`, use [`ibex-symbolic-bus-matrix-wrapper-known-cache-inputs.sv`](fixtures/ibex-symbolic-bus-matrix-wrapper-known-cache-inputs.sv). It adds `ic_scr_key_valid_i` to `KnownInputs_M`, while leaving the value symbolic between 0 and 1. This models a driven digital handshake input and prevents an undriven `Z` from propagating into CSR readback. It also forwards `ResetAll`; the current fixture SHA-256 is `c4d2c5eafedc4fee01647d4f2984882bfd228f7c5a23000487e11a7f2c5c2b03`. The earlier ICache sweep used the previous fixture hash `91fbf1f1350a162481ba6a43483268a34883d100bdd10245d8635ad8d543b2c4`; its `ResetAll` value was 0, so the added pass-through preserves that run's effective core configuration.

Set `ResetAll=1` explicitly when the test is intended to initialize every resettable core register. With the default `ResetAll=0`, some writeback state is intentionally unreset and may propagate X values in four-state analysis. Record the selected value with each sweep; a counterexample from the unreset configuration and a pass from the fully reset configuration are different environment results.

```powershell
python prototype/benchmark/qualify_ibex_four_state.py --project <four.q3a> --executable <q3aformal-sourcecheck.exe> --checker <q3aformal-proofcheck.exe> --output <new-report.jsonl> --steps 3 --memory-mib 2048
```

The sweep takes its property inventory from the lowered model. It checks each assertion and cover separately at the requested bound. It regenerates queries from RTL, runs the standalone checker on proof certificates, and replays witnesses. The report stores the input and executable hashes, per-property outcomes, and verification results. Each case uses a temporary evidence directory to keep disk use bounded. A bounded pass covers the selected sample range under the project assumptions. A replayed counterexample records a property violation under those same assumptions.

After an interrupted sweep, repeat the original command with `--resume` and the same report path. The runner locks the report before writing and validates the source and executable hashes, options, and completed property order before continuing.

To reproduce the directed store, copy the [protocol fixture](fixtures/ibex-store-protocol.svh) into the harness module before `endmodule`. Use the same Secure Ibex configuration and select `c_store_accepted` with `--steps 6`, `--assume-binary-async-reset`, and a new evidence directory. Run `dev-prove-four-state` and `dev-verify-four-state` with the same property options. The fixture models immediate grants, one-sample responses, and fixed instruction and register data.

Add `define Q3A_IBEX_LOAD 1` to the project and select `c_load_writeback` to use the load case. The cover requires an accepted word read from `0x80000100`, followed one sample later by a response and the write of `0x89ABCDEF` to register `x3`.

For the jump case, use `define Q3A_IBEX_JUMP 1` instead and select `c_jump_redirect` with `--steps 7`. The cover checks that the core selects the jump from the boot instruction and that the memory interface accepts a fetch at the expected target.

Use `define Q3A_IBEX_C_ADDI 1` with `c_compressed_addi_writeback` and `--steps 6` for the compressed instruction case. Use `define Q3A_IBEX_MUL 1` with `c_multiply_writeback`, `--steps 7`, and `parameter RV32M ibex_pkg::RV32MFast` for the fast multiplier case. Both covers check the result written to `x3`.

For counterexample triage, use the [symbolic bus fixture](fixtures/ibex-symbolic-bus.svh) in place of the directed fixture. It constrains startup reset, allows memory wait states with one outstanding request per port, and keeps known instruction and data words symbolic. Select individual cases by passing `--property NAME` more than once to the sweep runner. Use both `c_symbolic_instruction_response` and `c_symbolic_data_response` to check reachability of the protocol assumptions. The separate `c_symbolic_stalled_response` cover requires a fetch stall before grant and a response stall after grant.

For Secure Ibex with the prefetch buffer selected, add `define Q3A_IBEX_TWO_FETCHES 1` to let the instruction port use both pending slots. The data port retains a single outstanding request. Use `--steps 6` for `p_fetch_pending_count`, `c_fetch_two_pending`, and `c_fetch_drain_two`. The assertion compares the harness transaction count with the RTL queue occupancy. The covers exercise the full queue and its drain across two responses.

Add `define Q3A_IBEX_FETCH_ORDER 1` alongside the two-fetch option for the directed ordering case. Connect the DUT's 32-bit instruction data input to `ordered_instruction_word` in the harness. Use `--steps 8` for `p_fetch_write_order` and `c_fetch_ordered_writeback`. The memory responder sends distinct `ADDI` instructions for the first two responses. The property checks the order of the resulting register writes.

Add `define Q3A_IBEX_FETCH_REDIRECT 1` alongside the two-fetch option for the redirect case. Keep instruction data symbolic. Use `--steps 6` for `p_redirect_discards_old_response` and `c_redirect_discards_old_response`. The monitor tracks requests already granted before a redirect and checks whether their later responses are discarded before they enter the fetch FIFO.

For the full core with the instruction cache instantiated, forward `ICache=1` from the top harness to `ibex_core` and add the original `ibex_icache.sv` to the project. Include [the startup cache monitor](fixtures/ibex-cache-boot.svh) alongside the directed compressed instruction fixture. Use `--steps 6` for the tag invalidation assertion, scramble-key cover, and compressed writeback cover during cache startup.

For the complete cold scan, select `ibex_cache_invalidation` as the top and list the original `ibex_pkg.sv`, `ibex_icache.sv`, and [the standalone harness](fixtures/ibex-cache-invalidation.sv) as source files. Keep `FPV_ON=1` and the four-state development profile. At `--steps 260`, `p_cache_clear_order` checks tag write order and `c_cache_full_invalidation` covers the end of the scan.

Add `define Q3A_IBEX_CACHE_REFILL 1` for the refill-and-hit case. The harness models tag and data RAM for one index, completes the normal cold scan, fetches a two-word line and then accesses that line again. Generate a 277-row stimulus file with reset low at sample 0 and high thereafter. The reset-interval bit is zero throughout. The input order is `rst_ni` followed by `__q3a_async_reset_between_rst_ni`.

```powershell
python -c "from pathlib import Path; Path('cache-refill.q3astimulus').write_bytes(b'Q3A_FOUR_STATE_STIMULUS_1\n00\n' + b'10\n' * 276)"
q3aformal-sourcecheck dev-replay-four-state cache-refill.q3a --property c_cache_refill_then_hit --stimulus cache-refill.q3astimulus --steps 276 --assume-binary-async-reset --vcd cache-refill.vcd
```

The supplied trace covers both words from cache. The unrestricted 276-step SAT query reached the host memory ceiling.

For the software-enable case, use the full Secure Ibex core with `ICache=1`, the default cache geometry, and cache error correction disabled. Insert [the software-enable fixture](fixtures/ibex-cache-software-enable.svh) inside the wrapper containing `ibex_core dut`. Connect the following DUT inputs to the fixture. Keep `FPV_ON=1`.

| DUT input | Fixture connection |
| --- | --- |
| `instr_gnt_i` | `cache_request_grant` |
| `instr_rvalid_i` | `cache_reply_q` |
| `instr_rdata_i` | `cache_reply_word_q` |
| `ic_tag_rdata_i` | `cache_tag_read` |
| `ic_data_rdata_i` | `cache_data_read` |
| `ic_scr_key_valid_i` | `1'b1` |
| `fetch_enable_i` | `cache_fetch_enable` |

Use `dev-lower-four-state` to obtain the input order and widths. Generate 321 stimulus rows with `boot_addr_i=0x80000000`, reset low at sample 0 and high afterward, and all other inputs zero. Replay `c_core_software_enabled_cache_hit` with `--steps 320 --assume-binary-async-reset`. Define `Q3A_IBEX_SKIP_CACHE_ENABLE 1` and use the same stimulus for the negative control.

Add `--check-assertions` to collect the original concurrent assertion results on the same trace. Keep the cover result, completed obligation counts and trace-boundary counts together when comparing configurations.

For the configuration matrix, define `Q3A_IBEX_CACHE_DELAY_FIRST_JUMP 1` and forward `BranchPredictor` and `WritebackStage` to the core. The fixture places two no-operation instructions before the first jump so speculative target fetches can start after the cache is enabled. Use the same stimulus for all four parameter combinations and for the no-operation control.

### Secure Ibex exception and interrupt entry

Use the baseline Secure Ibex manifest with `FPV_ON=1` and the instruction cache disabled. Insert [the trap program fixture](fixtures/ibex-trap-program.svh) inside the wrapper. Connect `dut.instr_gnt_i` to `trap_grant`, `dut.instr_rvalid_i` to `trap_response_q`, and `dut.instr_rdata_i` to `trap_word_q`. The fixture grants each requested fetch immediately and returns its instruction on the next sample.

Generate 19 stimulus rows in the input order reported by `dev-lower-four-state`. Keep `rst_ni=0` at sample 0 and `1` afterward. Set `boot_addr_i=0x80000000`, `fetch_enable_i=0b0101`, and all remaining bits to zero except `irq_software_i` in the interrupt cases. Include the synthetic reset-interval input exactly once in the listed input order. Omit the sampling clock.

| Program | Manifest defines in addition to `FPV_ON=1` | Cover |
| --- | --- | --- |
| Illegal compressed instruction | None | `c_illegal_instruction_handler` |
| Enabled machine software interrupt | `Q3A_IBEX_SOFTWARE_IRQ=1` | `c_software_irq_handler` |
| Pending machine software interrupt with global enable clear | `Q3A_IBEX_SOFTWARE_IRQ=1`, `Q3A_IBEX_IRQ_MASKED=1` | `c_software_irq_pending_masked` |

Set `irq_software_i=1` throughout both interrupt cases. Run `dev-replay-four-state` with `--steps 18 --assume-binary-async-reset --check-assertions` and the named cover. On the masked case, replay the same stimulus against `c_software_irq_handler` and expect `TRACE_NO_MATCH`.

### Secure Ibex load and store access faults

Use the trap program wrapper and define `Q3A_IBEX_DATA_ACCESS 1`. Connect the core data grant, response valid, and error inputs to `trap_data_grant`, `trap_data_response_q`, and `trap_data_error`. Connect the core read data input to `32'h89abcdef`. The responder grants a request immediately and responds one sample later. The default program runs `LW x3, 256(x0)`. Add `Q3A_IBEX_DATA_STORE 1` for `SW x0, 256(x0)`.

Replay `c_data_access_fault_handler` with `--steps 24 --assume-binary-async-reset --check-assertions`, using the startup values above and all interrupts and debug requests inactive. The cover checks the bus error, the handler entry, and the architectural reads of `mcause`, `mepc`, and `mtval`. The assertion checks that the following instruction's register write is suppressed. The load assertion also checks that `x3` is never written after the faulting transaction is accepted.

For the success controls, add `Q3A_IBEX_DATA_ACCESS_OK 1` and replay `c_data_load_writeback` or `c_data_store_following_writeback`. Replay `c_data_access_handler_fetch` on the same stimuli to check for an unexpected handler fetch. Repeat with `WritebackStage=1` forwarded to the core.

### Secure Ibex instruction access fault

Use the same trap program wrapper and define `Q3A_IBEX_INSTR_ACCESS 1`. Connect `instr_err_i` to `trap_instruction_error`. The fixture reports an error with the delayed response for the fetch at `0x80000080`. Replay `c_instruction_access_fault_handler` with `--steps 24 --assume-binary-async-reset --check-assertions`. It checks the handler fetch and architectural reads of `mcause=1`, `mepc=0x80000080`, and `mtval=0x80000080`. The `p_instruction_access_fault_no_writeback` assertion checks that the faulting instruction does not write `x3`.

Add `Q3A_IBEX_INSTR_ACCESS_OK 1` to suppress the response error. Replay `c_instruction_access_success_writeback` to check that `ADDI x3, x0, 42` completes. Replay the fault handler cover against the same successful stimulus to check that it remains unreachable. Repeat the fault trace with `WritebackStage=1` forwarded to the core.

### Secure Ibex conditional branches

Define `Q3A_IBEX_BRANCH 1` and use the same startup values. The taken program executes `BEQ x0, x0, +16`, skips the fall-through register write, and writes `42` to `x3` at the target. Add `Q3A_IBEX_BRANCH_NOT_TAKEN 1` for `BNE x0, x0, +16`; it writes `17` to `x3` on the fall-through path and loops before the taken target. Use a 21-row stimulus and `--steps 20 --assume-binary-async-reset --check-assertions`. Replay both `c_branch_taken_target_writeback` and `c_branch_fallthrough_writeback` on each program. Repeat with `WritebackStage=1` forwarded to the core.

### Secure Ibex debug halt and return

Use the same wrapper, fixture and startup values. Define `Q3A_IBEX_DEBUG_RETURN 1` and use the default debug halt address `0x1A110800`. Generate 25 rows with `debug_req_i=1` for samples 5 through 9 and zero elsewhere. Replay `c_debug_halt_and_return` with `--steps 24 --assume-binary-async-reset --check-assertions`. The cover checks the halt-request cause, the saved program counter, the return fetch and the resumed instruction's register write.

Repeat with `DbgTriggerEn=1` forwarded to the core to exercise the configuration with trigger registers instantiated. For controls, keep the request low or assert it only at sample 5 and use the same cover. To check the illegal return path, use `Q3A_IBEX_DRET_OUTSIDE_DEBUG 1` by itself, keep the request low and replay `c_illegal_instruction_handler`.

To test an armed hardware execution trigger, keep `DbgTriggerEn=1` and add `Q3A_IBEX_DEBUG_PROGRAM_TRIGGER 1` alongside `Q3A_IBEX_DEBUG_RETURN 1`. Use 33 rows with the same debug request timing and select `--steps 32`. The first debug handler programs the target address `0x00000010` through `tdata2` and sets the execute bit through `tdata1`. After `DRET`, the normal program jumps to the armed address. Replay `c_debug_hardware_trigger` for the second entry and `c_debug_trigger_target_writeback` for the target instruction. With `Q3A_IBEX_DEBUG_TRIGGER_MASKED 1` added, the second entry cover misses and the target instruction writes `85` to `x7`.

## Secure Digital reader protocol qualification

Stage the unchanged Secure Digital (SD) reader sources and the [protocol fixture](fixtures/sd-reader-protocol.sv) in one folder. The qualified Secure Hash Algorithm 256-bit (SHA-256) values are listed below. Copy the fixture as `history.sv`.

| Source | SHA-256 |
| --- | --- |
| `sd_reader.sv` | `0061e67184e7cf191839c330c807c15c88462f3fba708fb8068b0953dd3581eb` |
| `sdcmd_ctrl.sv` | `67908427ae003265e7d72638c078ca2880054485f9fd998249ef3db7f56366bb` |

Save this manifest as `history.q3a` beside the three sources.

```text
Q3AFORMAL_PROJECT 2
top sd_protocol_probe
source systemverilog "sdcmd_ctrl.sv"
source systemverilog "sd_reader.sv"
source systemverilog "history.sv"
option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT
option event_cnf compact-v3
```

Use `dev-prove-events` with `p_wait_request` and `p_done_state`, then revalidate their saved certificates with `dev-verify-event-proof`. Use `dev-check-events --frames 2` with `p_init_order` and `p_read_order` to check three global frames. Run the deliberately false `p_negative_init` with the same bound and revalidate the resulting witness with `dev-verify-events`. The fixture uses the original default configuration and leaves external inputs unconstrained. [Qualification results](../../docs/Q3AFORMAL_REVIEW_AND_OPTIMIZATION.md#systemverilog-compatibility-and-real-design-qualification)
