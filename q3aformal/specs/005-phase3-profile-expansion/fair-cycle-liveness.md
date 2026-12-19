# Fair-cycle liveness kernel

This Phase 3 development component decides whether a finite, explicit product graph admits a fair infinite execution whose suffix remains in a monitored violation region. The graph must define the complete design and obligation-monitor state, every initial vertex, and every allowed edge. The caller labels each vertex as pending or clear and supplies a 64-bit set of state justice conditions. Each required justice condition must be visited infinitely often. The search permits finite dead ends and does not add self-loops to them. [Generalized temporal-property model checking](https://orbi.uliege.be/bitstream/2268/164300/1/CVWY%20FMSD%2092.pdf)

| Outcome | Checked evidence |
| --- | --- |
| `Violation` | An initial prefix followed by a nonempty cycle that stays in the pending region and encounters every required justice label. |
| `NoViolation` | A fair execution of the environment plus evidence that every reachable pending cycle misses a required label. |
| `NoFairExecution` | Evidence that every reachable cycle misses a required label. Use this outcome to diagnose the environment. |
| `InvalidGraph` | An initial vertex or edge endpoint is outside the graph. |

## Search and independent validation

The search computes prefix reachability across the full graph, then iteratively partitions reachable pending vertices into strongly connected components. A component can sustain a fair cycle if it contains a directed cycle and its combined justice labels cover the required set. The extracted counterexample visits a representative of each required condition and returns to the loop entry. The loop may traverse a vertex more than once. The search also checks the complete reachable graph for a fair execution when it finds no violation cycle.

The independent validator checks each witness edge, the initial state, cycle closure, its pending-region membership, and the justice labels on the loop. For an exclusion, it checks that the recorded reachable set contains every initial vertex and is closed under every edge. Rank may stay equal or increase within the search region, so a closed loop must remain at one rank. Every rank either has a single vertex without a self-edge or lacks a required justice condition. A checker can therefore validate the exclusion locally without rerunning the strongly connected component search.

## Check a SystemVerilog design

Build with `-EnableDevelopmentLiveness` to add the explicit liveness command. The query takes one-bit RTL signal names from the elaborated model. It checks that every request has a response at the same sample or at a later sample. Each repeatable `--justice` predicate requires its named signal to be high infinitely often. The command applies the project's same-sample scalar assumptions at each vertex. A temporal implication or a delayed sequence in an assumption is rejected.

```powershell
.\prototype\source\source_manager\build.ps1 -EnableDevelopmentLiveness `
    -Output evidence\live-local\q3aformal-sourcecheck.exe
& .\evidence\live-local\q3aformal-sourcecheck.exe dev-check-liveness project.q3a `
    --request req --response ack --justice grant
```

Each graph vertex includes the sampled state, an assignment to every unbound signal, and one obligation bit. At an edge the next-state equations update together and the successor can take any legal assignment for its new sample. The graph starts from samples that satisfy the generated history-valid initialization and all frame-zero constraints in the transition model. In direct-signal mode with a product manifest, startup reset declarations constrain these initial samples. Subsequent samples follow the original RTL equations and the same-sample assumptions. The obligation bit starts clear and becomes set on an unacknowledged request. It stays set until a response. This is the non-counted eventual-response property. One response may discharge several earlier requests.

The default and maximum graph sizes are 65,536 reachable sample vertices and 1,048,576 edges. The builder starts with legal initial samples and expands only their reachable successors. Use `--max-vertices` and `--max-edges` for lower limits. The builder stores each distinct sampled design state once, across as many 64-bit words as needed up to 8,192 total registered state bits. Individual state signals may be up to 64 bits. An initial sample enumerates only unconstrained register bits and free inputs. Later samples enumerate free inputs for the reachable next state. At most 65,536 input assignments are considered per state. The combined initial enumeration and the total candidate sample evaluations are each capped at 1,048,576, including samples rejected by assumptions. `--timeout-ms`, `--memory-mib`, and `--cancel-file` use standard run controls. A cutoff returns an incomplete result. `NO_FAIR_EXECUTION` also returns the incomplete exit class, since the requested fairness leaves no admissible infinite execution.

A conclusive JSON result identifies the elaborated model, manifest, build, and query signals. For a lasso it includes packed sample data, the signal layouts in least-significant-first order, and the closing sample that repeats the sample at `loop_start`. Packed inputs and state layouts up to 53 bits use JSON numbers. Wider state layouts add `"state_encoding": "hex"` and encode each `path[].state` as a hexadecimal string with a `0x` prefix. The reported width remains in `state_layout`, including leading zero bits omitted from the string. The native component validates evidence against the generated graph before returning a result. [Source fixture and independent replay](test_source_liveness.ps1) · [Qualification](../../evidence/p3-live-source/source-tests/qualification.json)

### Named SystemVerilog Assertions

Set `option profile Q3A-LIVENESS-DEVELOPMENT` in a version 2 project manifest. The build flag `-EnableDevelopmentLiveness` makes that profile available. Select an inline assertion label or the label of an assertion that instantiates a named property.

```systemverilog
p_reply: assert property (@(posedge clk) (req && enable) |-> s_eventually ack);
p_next_reply: assert property (@(posedge clk) req |=> s_eventually ack);
p_window_reply: assert property (@(posedge clk) first_match(req ##[1:3] accept) |=> s_eventually ack);
```

`|->` allows a response on the triggering sample. `|=>` starts looking from the next sample. Both require an actual response at some eligible future sample along every admissible infinite run. The antecedent accepts finite single-clock sequences within the 128-sample offset limit, including named sequences, finite ranges, positive bounded repetition, and finite composition. Each matching endpoint launches the response obligation. The `s_eventually` response is a same-sample Boolean expression. The forms `s_eventually [m:$] response` and `strong(##[m:$] response)` apply a constant minimum delay to each antecedent endpoint. The elaborator appends a true term at that offset to each finite antecedent path, then uses the existing eventual-response monitor. `|=>` keeps its additional tick. The combined antecedent path and delay must fit the 128-sample monitor limit. The finite-window forms are described below. Sampled-history functions in these operands and liveness assumptions or covers remain outside the profile. Justice constraints are supplied separately as one-bit RTL signals. [IEEE Std 1800-2017, sections 16.12.7 and 16.12.13](https://fpga.mit.edu/6205/_static/F25/documentation/1800-2017.pdf)

```powershell
& $exe dev-check-liveness project.q3a --property p_reply --justice grant --evidence reply.q3live
& $exe dev-verify-liveness project.q3a --property p_reply --justice grant --evidence reply.q3live
```

The overlapped monitor updates its outstanding bit with `(outstanding || antecedent) && !consequent`. The nonoverlapped monitor updates it with `(outstanding && !consequent) || antecedent`. This preserves a new nonoverlapped obligation even when the same sample answers an earlier request. A violating loop must keep the outstanding bit set and the consequent false. If a request never receives an eligible response, an infinite continuation eventually stays in that region. Conversely, an infinite continuation in that region contains a request whose response never arrives.

The evidence binds the selected assertion label and the regenerated model. Use the originating executable for archives created before named-property support. The direct `--request` and `--response` form remains available. Bounded model checking, k-induction and Property Directed Reachability reject attempts to prove the unbounded assertion and continue to handle their supported safety properties. [Named SVA regression](test_sva_liveness.ps1) · [Windows qualification](../../evidence/p3-live-sva/qa/qualification.json)

### Save and reopen evidence

Pass `--evidence FILE` to save a checked `.q3live` result. Replay it with the original project, predicates, justice list in the same order, and graph limits.

```powershell
$exe = '.\evidence\live-local\q3aformal-sourcecheck.exe'
& $exe dev-check-liveness project.q3a --request req --response ack --justice grant --evidence result.q3live
& $exe dev-verify-liveness project.q3a --request req --response ack --justice grant --evidence result.q3live
```

The saved file records the model, manifest and build digests, the exact query, and either a lasso, a rank exclusion, or both. The reopener regenerates the source graph and checks the stored proof or witness without rerunning the cycle search. The JSON result retains the original semantic status and includes `evidence_revalidated: true` and the evidence digest. A copy of an identical project at a different path can be used to reopen the artifact. The original build identity is required.

Publication stages and checks the complete file before moving it to its destination. A pre-existing path is preserved. [Archive regression](test_liveness_evidence.ps1) · [Windows archive qualification](../../evidence/p3-live-archive/qa/qualification.json)

A parameterless module property may be referenced by its name or by an empty call. It can be the assertion body, a nexttime operand, or an implication consequent. The reference resolves within the declaring module. A declaration without a clock takes the caller's clock. An explicit clock must resolve to the same signal and edge. For a child module, two clock ports connected directly to the same top input satisfy this requirement. A root check must establish a sampling clock, either on the assertion or on the declaration it calls directly.

```systemverilog
property held_for_two;
  s_always [0:1] valid;
endproperty
a_hold: assert property (@(posedge clk) req |-> s_nexttime [2] held_for_two());
```

Property references can form acyclic chains. A property used as a temporal operand may contain a supported standalone temporal property or a same-sample Boolean predicate. The profile rejects a nested implication, a declaration with `disable iff`, nonempty argument lists, cycles, and a mismatched clock at the reference. [IEEE 1800-2017 §16.12.1](https://fpga.mit.edu/6205/_static/F25/documentation/1800-2017.pdf#page=423)

### Generated liveness assertions

A single-clock liveness assertion can occur inside a generate loop or the selected branch of generate-if or generate-case in the top or a child module. Select the assertion by its elaborated path, for example `--property 'u_child.lane[0].a_ready'`. Inactive branches contribute no check. Inline expressions see the current generate instance's `genvar` values, local parameters and signals. References to module-scope sequences and properties preserve their declaration's signal and constant bindings, even when a generate block declares a local name with the same spelling.

Use an inline `@(posedge clk)` or call a module property with its own explicit clock. In the latter form a local signal with the same name does not change the declared clock binding. A generated child uses one local clock that maps directly to the top clock; a different sampling domain is rejected. [IEEE 1800-2017 §27](https://fpga.mit.edu/6205/_static/F25/documentation/1800-2017.pdf#page=787)

Parameterless property and sequence declarations can also appear inside a generate block. The declaration belongs to each elaborated iteration independently. Lookup starts in the current block and searches enclosing scopes. A call from an inner block evaluates the body using its declaration's signals, local parameters and genvar values. For example, a property declared in `lane[1]` continues to use that block's `WAIT` when an inner assertion calls it, even if the inner block also declares `WAIT`. An explicit event on a local property uses the declaration's clock binding. Duplicate names in one scope and recursive references are rejected. [IEEE 1800-2017 §§23.9 and 27](https://rfsoc.mit.edu/6S965/_static/F24/documentation/1800-2017.pdf#page=730)

### Unbounded consecutive hold

The liveness profile supports `strong(hold[*m:$] ##0 done)` and `strong(hold[*m:$] ##1 done)` as implication consequents for same-clock Boolean operands. The minimum is positive and no more than 128. The forms `[*1:$]` and `[+]` are equivalent. The reduction holds each launch in the eligibility pipeline until offset `m-1` for `##0` or `m` for `##1`. An attempt still in the pipeline requires hold even if an older attempt is closing on the same sample. All eligible attempts share the current response predicate. Failure of a required hold sample is remembered, and missing termination is checked by the same fair-cycle engine as strong until. The explicit graph engine still applies its state-space limits.

### Until and nexttime

The liveness profile accepts `hold until done`, `hold until_with done`, `hold s_until done`, and `hold s_until_with done`. Both `_with` forms require hold on the first sample where done is true. With the weak forms, a fair execution may continue indefinitely with hold true and done false. The strong forms require a terminal sample. All four forms accept same-sample Boolean operands on one clock, directly in an assertion or after an implication. Nonoverlapped implication adds one sample before the consequent starts.

The four forms share the active-attempt monitor and latched hold-failure state. A weak until attempt requests a violating lasso only after a failure. A strong until attempt also requests one while termination is outstanding. The archive records the monitor state and a fair continuation. [IEEE 1800-2017 §16.12.12](https://rfsoc.mit.edu/6S965/_static/F24/documentation/1800-2017.pdf#page=435)

`nexttime predicate` and `s_nexttime predicate` check a same-sample Boolean predicate at offset one. The indexed forms `nexttime [n] predicate` and `s_nexttime [n] predicate` check exactly offset `n`, with a constant `0 <= n <= 128`. Offset zero checks the consequent's starting sample. Both forms agree under this profile's fair infinite, single-clock semantics. They reuse the exact-window delay line and the synchronous abort rules. [IEEE 1800-2017 §16.12.10](https://fpga.mit.edu/6205/_static/F25/documentation/1800-2017.pdf#page=432)

Nexttime may also delay another nexttime, a supported `always` or `eventually` form, a parenthesized `until` form, or a supported `strong` sequence form. Synchronous aborts may wrap an operand at any of these delay boundaries, including a single Boolean sample. The total consequent offset through the last finite endpoint, or through the minimum delay of an unbounded window, is at most 128 samples. The implication's additional sample is separate. An abort starts when its own operand starts, stays active until that attempt completes, and takes precedence over deeper guards if they fire together. An abort outside a nexttime can cancel during the delay, while an abort inside it cannot affect an attempt that has yet to reach that operand. The monitor uses a shared Boolean delay pipeline for all launches on the same clock. [IEEE 1800-2017 §§16.12.10 and 16.12.14](https://fpga.mit.edu/6205/_static/F25/documentation/1800-2017.pdf#page=432)

### Standalone and bounded eventual responses

Standalone `s_eventually response` starts a new obligation at each sample. The response can complete an obligation at its start or a later sample. Standalone ranged forms and implication consequents accept `s_eventually [m:n] response` and `strong(##[m:n] response)` with inclusive, constant bounds up to 128. The response must be a same-sample Boolean expression. Nonoverlapped implication adds one sample before the window starts.

A delay line retains immature requests for the first `m` samples. Once a request becomes eligible, each response services all currently eligible requests. It is therefore sufficient to track the age of the oldest eligible request with one counter. An exact window requires only the delay line. A constant true response with no consequent rejection completes at the first eligible sample of every fair infinite execution, so the engine can omit the delay monitor for that case. An expiry generates a sticky failure and the VCD signal `__q3a_liveness_deadline_miss`. The proof and archive still check the complete fair-run suffix. [IEEE 1800-2017 §16.12.13](https://rfsoc.mit.edu/6S965/_static/F24/documentation/1800-2017.pdf#page=436)

### Always and finite weak eventually

`eventually [m:n] predicate` requires at least one true sample within the window. For a same-sample Boolean predicate it has the same result as `s_eventually [m:n] predicate` on a fair infinite execution.

`always predicate` checks every sample from the consequent start. `always [m:$] predicate` starts checking at offset `m`. `always [m:n] predicate` and `s_always [m:n] predicate` check every sample in the inclusive finite window and agree on fair infinite executions. These forms work directly as assertions or after `|->` and `|=>`. Nonoverlapped implication adds one sample before offset zero. Finite bounds satisfy `0 <= m <= n <= 128`. An unbounded window accepts `0 <= m <= 128`.

The finite always monitor keeps the age of the youngest eligible attempt, since all older eligible attempts expire no later than it does. A separate delay line retains immature starts. An unbounded always monitor retains one active flag after the first request matures. Synchronous abort rules apply to each active window. In an exported waveform, `__q3a_liveness_always_miss` marks the sample where an active window sees a false predicate. [IEEE 1800-2017 §16.12](https://fpga.mit.edu/6205/_static/F25/documentation/1800-2017.pdf#page=422)

### Synchronous abort

Wrap a complete unbounded liveness assertion in `sync_accept_on(guard)` or `sync_reject_on(guard)`. The guard is a Boolean expression at the current sample on the shared clock. Nested wrappers select the first active guard in lexical order. The selected guard takes precedence over a completion on the same sample. An accept clears pending matches, delayed launches and response obligations. A reject records a sticky failure. The sticky bit also retains a completed hold violation if a later sample accepts a subsequent attempt. [IEEE 1800-2017 §16.12.14](https://fpga.mit.edu/6205/_static/F25/documentation/1800-2017.pdf#page=437)

The explicit graph, Property Directed Reachability (PDR), and the reopener share the source monitor. An archived violation includes a fair suffix. A lasso head covers the abort and hold monitor state in addition to the design state. Sampled-history guards and asynchronous aborts still require separate lowering.

A synchronous abort may also wrap the liveness consequent of `|->` or `|=>`. Its scope begins with the consequent evaluation. The monitor preserves any antecedent paths and nonoverlapped starts that have yet to enter that scope. A consequent rejection can trigger while a response waits for its minimum delay, and a later guard cannot reject an already completed attempt. If an outer and consequent guard activate together, the outer operator determines the outcome.

### Inspect the loop waveform

Add `--vcd FILE` when reopening an archive that contains a verified loop. The exporter reconstructs every waveform sample from the RTL model and the stored state and input assignments. It emits the prefix, one traversal of the loop, and the final sample that closes it.

```powershell
& $exe dev-verify-liveness project.q3a --property p_reply --justice grant `
    --evidence reply.q3live --vcd reply.vcd
& $exe trace view-vcd reply.vcd | Set-Content reply.html -Encoding utf8NoBOM
```

Under `__q3a_liveness`, `request` and `response` show the evaluated query predicates. For ranged liveness, the request signal shows when a delayed antecedent endpoint reaches the eventual-response monitor, with any nonoverlapped tick still carried by that monitor. `outstanding` shows the monitor state before the current sample updates it. `loop_start` marks the loop entry, `loop_active` spans the loop, and `loop_close` marks the repeated closing sample. The exporter supports a violating loop or a feasible fair loop. An archive reporting `NO_FAIR_EXECUTION` has no loop to export.

Q3AFormal's View VCD tool can read this Value Change Dump (VCD) file and produce a standalone HTML waveform. The wave is a debug derivative and the original `.q3live` file carries the evidence for source revalidation. The export reports its SHA-256 digest and preserves an existing destination. [Waveform regression](test_liveness_vcd.ps1) · [Windows qualification](../../evidence/p3-live-vcd/qa/qualification.json)

## Symbolic development engine

Use `dev-check-liveness ... --engine pdr --evidence DIRECTORY` for the same request–response query and justice constraints described above. The reduction records the complete RTL state and the outstanding-response bit at a nondeterministically selected sample. It looks for a nonempty loop that returns to that state, remains eligible throughout the period, and visits every requested justice condition. An inadmissible sample permanently disables recording so finite dead ends cannot become spurious fair cycles. A separate reduction establishes whether the environment admits any fair run. [State-recording reduction](https://cca.informatik.uni-freiburg.de/papers/BiereArthoSchuppan-FMICS02.pdf)

### Bounded probes and PDR

Before Property Directed Reachability (PDR) searches a small reduced model, a bounded SAT query checks for a replayable loop. The default is 16 transitions, capped by `--max-depth`. Set `--bounded-probe-frames N` from 0 to 32. Models with more than 512 source signal bits skip the optional probes. A value of 0 disables both probes.

For models with 48 to 256 registered bits and a monitor whose request marks a failure, the symbolic command can first explore an explicit graph with limits of 2,048 vertices, 16,384 edges, and 32,768 sample evaluations. A graph witness must replay against the full source transition model with the required fairness. A graph with no observed request can propose clauses from constant bits and correlations between active monitor stages and design register bits. The canonical liveness-to-safety model checks those clauses for initiation, consecution and safety, using the normal independent DRAT proof checker. A cutoff or rejected candidate leaves the existing search in charge.

The graph can supply a witness longer than the SAT probe or the symbolic PDR depth. Archived symbolic witnesses accept up to 2,049 samples, with the existing artifact-size and replay checks. The JSON `search` object reports graph vertices, proposed clauses, and PDR search queries. The `phase_us` object reports time for graph exploration, reduction, bounded encoding and search, PDR, replay, and certification.

- `VIOLATION` returns a replayed prefix and violating loop in JSON. The closing sample repeats the loop-entry sample. This outcome creates no proof directory.
- `NO_VIOLATION` returns a replayed fair run and a three-obligation DRAT certificate ruling out a persistent response violation.
- `NO_FAIR_EXECUTION` publishes a DRAT certificate that rules out any fair loop. A timeout or resource limit remains inconclusive.

Reopen a certificate with `dev-verify-liveness ... --engine pdr --evidence DIRECTORY --proof-kind no-violation` or `--proof-kind no-fair-execution`. This regenerates the safety reduction from the exact query, then checks the certificate against the regenerated obligations. It verifies the exclusion certificate. The check command independently replays the fair-run or violation witness before emitting its JSON. Pass `--witness FILE` during symbolic checking to archive either kind of loop in the indexed trace format. The archive binds the source and manifest identities, build, exact query, ordered justice predicates, and witness kind. The saved loop starts at the indexed candidate and closes at the last frame. Reopening validates the RTL equations, initial constraints, assumptions, pending-response monitor, and justice conditions without running PDR again.

Use `--proof-kind violation --witness FILE` to replay a violation. Use `--proof-kind no-violation --evidence DIRECTORY --witness FILE` to revalidate both the exclusion certificate and the fair-run archive. A proof for `NO_FAIR_EXECUTION` has no loop to export. Add `--vcd FILE` when reopening a witness. The VCD marks the loop entry, active interval, closure, and outstanding response. The graph engine retains its evidence format and VCD workflow. `--max-depth` and `--max-queries` apply to symbolic searches. Host resource limits apply across the entire command.

## Windows qualification

The test independently enumerates closed walks using the product of vertex and accumulated justice labels. It compared the search and evidence validator on all directed three-vertex graphs, all pending labels, all assignments of two justice bits, and all four required masks, for 1,048,576 cases with a fixed initial vertex. Separate cases check multiple initial vertices, unreachable cycles, dead ends, a required bit at position 63, false witness and rank evidence, and a 100,001-vertex graph. [Regression source](test_fair_cycle.cpp) · [Qualification](../../evidence/p3-fair-cycle/qualification.json)

From the Q3AFormal workspace, compile and run the component test with a C++17 compiler.

```powershell
g++ -std=c++17 -O2 -Wall -Wextra -Wpedantic -Werror -static `
    -I prototype/source/liveness prototype/source/liveness/fair_cycle.cpp `
    specs/005-phase3-profile-expansion/test_fair_cycle.cpp -o fair-cycle-test.exe
.\fair-cycle-test.exe
```
