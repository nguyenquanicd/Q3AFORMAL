# Frontend and RTL/SVA Semantic Port Research

**Scope:** Source-grounded inventory for the Q3AFORMAL frontend, elaborator, four-state evaluator, and RTL/SVA lowering on branch `codex/rust-port-q3aformal`. The byte-oriented lexer and the exact `--lex FILE` command are ported; preprocessing, parsing, elaboration, lowering, and full profile conformance remain open.

## Current Rust evidence

`rust/frontend/src/lib.rs` ports the C++ lexer behavior and keeps token text as bytes so string/comment contents do not require lossy UTF-8 conversion. Five lexer tests pass, including a golden CLI output captured from the C++ baseline. The product `--lex FILE` path matches the C++ baseline on 224 checked-in SystemVerilog files with no stdout, stderr, or exit-code differences. The reader still has no RTL parser, preprocessor integration, or semantic-profile selection.

## Main finding: preserve profile boundaries

Q3AFORMAL does not have one flat SystemVerilog subset. The released profiles are selected from a manifest and must keep their existing accept/reject boundaries. `SyntaxProfile` distinguishes the released 0.9.1 profile, released 0.10 profile, and compile-time gated development profiles (`parser.hpp:463-491`). The source manager selects and validates a project profile before parsing (`source_manager/main.cpp:609-624, 4292-4298`). Development constructs in the parser must not accidentally become accepted in a released project merely because their grammar exists in the same parser.

The checked-in conformance matrix has 54 rows (46 `Supported`, 8 `Rejected`) labeled `Q3A-P0-R0.9.1`, specification revision `0.10`. It is useful for the released baseline but is not, by itself, a complete oracle for later source additions or the development profiles. The product specification describes the R0.10 extension in §15.1.1.1 and keeps its exact-width port rule and two-state behavior. Migration work should first reconcile matrix rows, source profile gates, build feature flags, and manifest profile IDs, then use the reconciled inventory as the compatibility contract.

## Source map

| Area | Primary implementation | Port-sensitive responsibility |
|---|---|---|
| Preprocessing | `q3aformal/prototype/source/frontend/preprocessor.cpp` and `preprocessor.hpp` | Include resolution, macro substitution/conditionals, token/source mapping; preserve which source file and location produced each token. |
| Lexing | `q3aformal/prototype/source/frontend/lexer.cpp:1-296`; Rust port in `rust/frontend/src/lib.rs` | Longest-match operators (`##`, `|->`, `|=>`, sized literals), strings/macros, byte offsets and line/column locations. The lexer preserves bytes; parse/profile layers classify invalid versus unsupported constructs. |
| AST/data types | `q3aformal/prototype/source/frontend/parser.hpp:113-463` | Typed declarations and source spans; packed dimensions, enum/struct fields, procedural statements, clock/reset events, properties and generate scopes. Important nodes include `StatementKind` (260), `ProceduralForSyntax` (274), `ProcessSyntax`/`AsyncResetSyntax` (338-355), property nodes (356-389), and `GenerateSyntax` (391 onward). |
| Parsing | `q3aformal/prototype/source/frontend/parser.cpp` | Module/type/package parsing (1014, 1511; typedef/enum/aggregate around 287-603); processes (1823); procedural loops (2208-2251); event controls (2546); `disable iff` (2588); SVA sequences/delays/repetition (2760-2880); generate and instances (2963, 3340); expression precedence and operands (3672 onward). |
| Constant evaluation and elaboration | `q3aformal/prototype/source/elaborator/elaborator.cpp` | Typed constant-expression evaluation (180 onward), generate resolution (1862-2165), hierarchy/port elaboration (`elaborate_top`, 2754 onward). Exact port-width mismatch is rejected around 2705; no implicit extension/truncation is inserted. |
| Transition IR | `q3aformal/prototype/source/lowering/lowering.hpp:16-261` | Typed expressions, equations, sequence terms/automata, property implication/history metadata, reset/edge flags, and T-IR schema identity (`Q3A-TIR-0.5`). Treat serialization fields and older bundle compatibility as part of the contract. |
| RTL/SVA lowering | `q3aformal/prototype/source/lowering/lowering.cpp`; `sequence_monitor.cpp`; `event_mask_source.cpp`; `horizon.cpp` | Expression sizing and indexed access, procedural assignment expansion, sequence automata, clock-event masks, asynchronous reset transforms, history guards and induction horizon. `event_mask_source.cpp:95-211, 720-916, 976-1073` contains reset alias and event scheduling logic; it is not a simple syntactic rewrite. |
| Four-state model | `q3aformal/prototype/source/four_state/word.hpp:12-68`, `word.cpp:33-276`, `source.cpp`, `sequence.cpp`, `proof.cpp` | Four values are encoded with two packed planes: `meta` marks unknown and `data` distinguishes X from Z (`word.hpp` comment and `word.cpp`). Truth, equality, case matching, conditional merge, arithmetic, indexed reads, reset, and sampled sequence evaluation must preserve X/Z distinctions. |

## Compatibility boundary to preserve

### Released profiles

- R0.9.1 and R0.10 use a two-valued product model. R0.10 adds a defined collection of integral operators/casts and packed type features; consult `Q3AFORMAL_SPECIFICATION.md:565-571` and matrix rows RTL-031 through RTL-042 for the exact list. Do not infer support for all SystemVerilog from the presence of a general operator token in the lexer.
- The released profile has exact-width module-port connections (`Q3AFORMAL_SPECIFICATION.md:577`) and rejects unsupported syntax before proof. The matrix labels X/Z runtime data as rejected (RTL-009) and marks asynchronous resets and multiple clocks outside the released profile (RTL-023/024 and spec §15.1.2).
- SVA released support is deliberately finite: concurrent assert/assume/cover, `|->`, `|=>`, constant/finite delays, positive bounded consecutive repetition, and guarded `$past`; zero-count repetition, unbounded delay/repetition, `disable iff`, multi-clock and liveness are not silently reinterpreted (`Q3AFORMAL_SPECIFICATION.md:589-611`, SVA matrix rows).

### Development profiles

- The parser exposes separate sampled-value, liveness, four-state, and event-mask profile IDs; compile-time definitions determine whether they can be selected (`parser.hpp:463-491`, `CMakeLists.txt` feature definitions). Their syntax presence does not make them product-release features.
- Async-reset event controls accept either comma or `or` separator when an event-mask/four-state profile provides the reset output slot. Only one clock and at most one reset edge are accepted in that parser path (`parser.cpp:1823-1842, 2546-2585`). Falling-edge clock handling and `disable iff` have separate profile gates (`parser.cpp:2546-2601, 2651-2700`).
- The four-state evaluator is a distinct execution path, not a Boolean solver flag. It uses explicit `Word` operations and separate combinational/state scheduling; porting it by coercing unknown values to 0/1 would change results.
- The event-mask lowering has stateful transformations for reset aliases, reset assertion between clock events, property sampling domains, and post-update `disable iff` reads (`event_mask_source.cpp:95-211, 720-916, 976-1073`). Preserve event ordering and edge alignment explicitly.

## Porting traps and design guidance

1. **Keep the original profile ID in every parsing/lowering context.** Use an explicit Rust `SemanticProfile` enum, with capability checks at both parse and lower boundaries. Avoid a collection of independent booleans that can accidentally enable an unsupported combination.
2. **Preserve diagnostics and source spans.** The C++ lexer/parser distinguish invalid input from unsupported input; CI and users rely on the result classification. Give Rust nodes stable `SourceFileId` and byte spans, deriving line/column for diagnostics without losing macro/include origins.
3. **Preserve language sizing and signedness.** The elaborator computes typed constants, context widths, packed range direction and enum identity. Rust integer operators are not a substitute for arbitrary-width packed arithmetic or SystemVerilog sizing. Keep widths explicit and test before truncation/sign extension.
4. **Treat procedural lowering as ordered next-state semantics.** Blocking assignments, nonblocking assignments, partial vector/field updates, nested `if`/`case`, loops and shared intermediates determine whether the model matches RTL. A direct tree-to-equation rewrite can change behavior or generate excessive duplicated expressions.
5. **Treat sequence matching as a finite automaton/monitor problem.** Bounded repetitions and delay ranges carry path/term budgets; `$past` introduces per-operand history validity. Leading `##` after implication and cover/assert polarity are source-visible semantics. Do not translate to a simpler next-cycle assertion.
6. **Keep development event semantics separate from released single-clock semantics.** Async reset, comma/`or`, negedge, multiple event masks and asynchronous `disable iff` require explicit event order. Never silently sample them as synchronous reset or synchronous disable.
7. **Preserve the elaborated hierarchy and names.** Generate scopes, arrays of instances, bind targets, hierarchical property operands and generated declaration resolution feed diagnostics and source mapping. Use interned `ModuleId`/`InstanceId`/`SymbolId` plus ordered scope paths; do not make string hashing/order observable.
8. **Separate implementation parity from known fixes.** The C++ tree contains a changing development profile and prior review issues. Keep any behavior correction separate from the translation and record it as an approved known difference with new cases.

## Recommended Rust port order

1. **Lexer ported:** tokenization, source locations, and the `--lex` command. Next port macro/include preprocessing with source mapping and diagnostics.
2. Profile identifiers/capability table and normalized syntax AST with stable IDs.
3. Integral constants, packed types, width/signedness rules, four-state `Logic`/`Word`, and expression typing.
4. Hierarchy, parameter override, package/type resolution, generate selection, exact-width port checks, and source-name resolution.
5. Procedural statements and transition-equation lowering, with explicit blocking/NBA/partial-write semantics.
6. SVA syntax into bounded sequence AST/automata, implication alignment, history guards, reset/clock context, and diagnostics.
7. Development-only four-state and event-mask scheduling as separately gated capabilities.
8. Cross-check the resulting serialized T-IR and evaluated traces against the C++ model before connecting the SAT engines.

Use compact IDs and arena-backed nodes to reduce string cloning and recursive heap allocation, but optimize only after parity. Keep `PackedValue`-equivalent limbs bounded and reusable; do not introduce unchecked indexing or unsafe code in the parser/lowering path.

## Characterization cases required before declaring these units ported

- Macro include/conditional expansion with source-location provenance; malformed versus unsupported token/construct classification.
- Profile matrix: identical input accepted in R0.10 and rejected in R0.9.1/development-only forms; ensure compile-time-disabled profiles reject explicitly.
- Width/sign boundary vectors at 1, 31/32/33, 63/64, configured maximum, signed minimum/maximum, mixed operand widths, ascending/descending packed ranges, and exact connected-port mismatch.
- Packed typedef/enum/struct and package constants, nested packed fields/arrays, static and dynamic index, assignment pattern, whole-aggregate and partial-field writes.
- Procedural `for` termination/bound rejection; nested `if`/`case` with shared expressions; blocking versus nonblocking update order; incomplete combinational assignment/latch rejection.
- Generate if/case/for, nested named scopes, duplicate names, arrays of instances, hierarchical reads, and bound properties in generated child instances.
- SVA leading consequent delay (`req |-> ##2 ack`), overlapped/non-overlapped timing, finite delay ranges, positive repetition bounds, zero/unbounded rejection, `$past` warm-up and reset interaction, plus supported/unsupported `disable iff` per profile.
- Async reset using both comma and `or`, active-high and active-low reset, reset asserted between clock samples, clock/reset coincident edges, alias/registered reset restrictions, and multi-clock simultaneous-edge ordering in the applicable development profile.
- Four-state truth tables for 0/1/X/Z, logical and bitwise operators, reductions, conditional merging, equality/case wildcards, unknown indices, X/Z literals, and two-state-profile rejection.

These are proposed parity cases, not a claim that they are all present in the current corpus. Existing known issues and the checked-in matrix should be reconciled before using the list as a migration gate.
