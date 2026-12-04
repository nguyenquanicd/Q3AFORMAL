# T-IR Model Port Research

**Purpose:** Record source-backed design choices and verification gaps for Rust T-IR and bundle parsing. `rust/json` and `rust/model` now contain a bounded JSON parser, owned T-IR data types, a writer, and the C++ replay-reader field subset; they are not wired into product commands.

## Finding

The Rust model foundation is implemented: `q3aformal-json` ports the C++ integer-only parser profile, and `q3aformal-model` ports owned source/T-IR types, JSON writing, and the replay reader for T-IR 0.3–0.5 fields. Five JSON tests and 19 model tests pass. Two representative C++ T-IR 0.5 outputs parse and serialize back byte-for-byte; focused tests cover 0.3 defaults, 0.4 split-history fields, numeric/hex initial values up to 65 bits, reset/history metadata, arrays, and escaping. The reader intentionally mirrors C++ omissions (for example, it does not restore elaboration parameters or development-only edge/reset annotations). These are initial gates, not bundle-corpus proof evidence.

Known compatibility boundary: Rust accepts valid UTF-8 JSON strings; the current C++ parser copies raw string bytes without validating UTF-8. Malformed UTF-8 therefore has different rejection behavior and must be resolved or explicitly excluded before bundle-reader cutover.

Keep the serialized T-IR schema separate from the in-memory proof model. Preserve the current public JSON field order and values first; only introduce interned IDs or arena storage in the runtime model after the compatibility gate passes.

## Source map

| Source | Relevant declarations | Port implications |
|---|---|---|
| `q3aformal/prototype/source/frontend/lexer.hpp:41-68` | `SourceLocation`, token metadata, and recursive cast/pattern annotations | Keep filename as a `String` and locations as explicit 1-based line/column plus byte offset. Use owned indices/spans; do not borrow from a token vector that the same syntax unit owns. |
| `q3aformal/prototype/source/frontend/packed_select.hpp:14-19` | `PackedBounds` and `PackedDimension` | These are small value types. Preserve signed 64-bit endpoints and declared direction; do not normalize ascending/descending bounds away. |
| `q3aformal/prototype/source/frontend/parser.hpp:113-176, 340-354, 463-494` | packed ranges/types, parameter syntax, async reset, process/profile enums | Semantic profiles distinguish released and compile-gated development behavior. Keep explicit profile identifiers and flags; do not collapse them into one permissive parser mode. |
| `q3aformal/prototype/source/frontend/parser.hpp:420-449` | `ParsedModule` and `SyntaxUnit` | AST expression references are token index spans. Preserve the exact token coordinates and source-unit ownership when this later becomes Rust syntax data. |
| `q3aformal/prototype/source/elaborator/elaborator.hpp:18-45` | `PackedMember`, ordered `PackedMembers`, and shared constant-array element storage | Rust equivalent should preserve member ordering and immutable sharing. Use `BTreeMap` for the public ordered map and `Arc<[PackedValue]>` or `Arc<Vec<PackedValue>>` only for the shared immutable array payload. |
| `q3aformal/prototype/source/lowering/lowering.hpp:16-26` | `TypedExpression` | Recursive tree with string-valued `kind`/`value`, width/sign, source location, child operands, optional enum tag, and source-only `module_capture`. Keep the marker; it affects lowering and must not silently enter a wire schema if the C++ serializer omits it. |
| `q3aformal/prototype/source/lowering/lowering.hpp:32-90` | memory shape, signals, constants | Preserve declared packed dimensions, enum identifiers, member layout, signedness, and optional wide constant/array data. `TIRConstant` shares large aggregate metadata and constant arrays in C++; avoid repeated deep clones. |
| `q3aformal/prototype/source/lowering/lowering.hpp:92-149` | equations and SVA sequence terms/automata | Preserve sequence order, positive repetition bounds, delay counts, transition state IDs, and source locations. `path_lengths` is construction metadata; the serializer emits the automaton instead. |
| `q3aformal/prototype/source/lowering/lowering.hpp:151-188` | `TIRProperty` and history-guard compatibility fields | Keep legacy property-wide guard fields as well as the T-IR 0.4 split antecedent/consequent fields. They are explicitly retained for bundle compatibility and diagnostics. |
| `q3aformal/prototype/source/lowering/lowering.hpp:190-235` | history guards, initial values, and `TIRModule` | Current default schema is `Q3A-TIR-0.5`. Preserve clocks, initial values, property order, combinational/next-state equation order, reset polarity map, and edge flags. The one-bit initial-value constructor rejects values above 1. |
| `q3aformal/prototype/source/lowering/lowering.cpp:11104-11342` | canonical T-IR serialization and streaming writer | Serializer is hand-written and emits fields in a stable order. It controls source identity, expression encoding, array constants, history state, resets, and edge metadata. Treat it as an independent compatibility unit rather than using generic struct serialization by default. |
| `q3aformal/prototype/source/bundle/verify_bundle.cpp:53-297` | bounded JSON value/parser used by bundle validation | Preserve integer-only number parsing, signed versus unsigned 64-bit values, duplicate-key rejection, Unicode escape/surrogate validation, byte diagnostics, and nesting limit 128. C++ copies raw string bytes without UTF-8 validation; current Rust parser rejects malformed UTF-8. |
| `q3aformal/prototype/source/bundle/verify_bundle.cpp:397-545` | T-IR replay model reader | Supports T-IR 0.3/0.4/0.5 but restores only fields used by replay. Match schema gates and defaults; do not call this a full T-IR deserializer. |

## Dependency shape

```text
q3aformal-four-state       q3aformal-json
        \                       /
         \                     /
          v                   v
           q3aformal-model
  common: SourceLocation, packed bounds/dimensions, async-reset metadata
  aggregate: PackedMember(s), immutable array constants
  expr: TypedExpression
  tir: signal/constant/equation, sequence, property, module
  serialize: canonical-order JSON writer
  deserialize: replay fields for T-IR 0.3–0.5
        |
        +--> later frontend syntax types and parser
        +--> later elaborator result types and elaboration algorithm
        +--> later lowering algorithm and canonical T-IR serializer
```

These crates exist and pass local gates, but neither is wired into the CLI app. The replay reader covers only fields restored by the C++ replay reader.

## Proposed Rust module split and order

Keep the first port as one small `q3aformal-model` crate with modules divided by ownership boundary. Do not make the crate depend on the C++-shaped frontend module: the current T-IR structs refer to frontend types, but Rust should move/re-export the few shared value types so the model crate remains below both frontend and lowering.

```text
rust/model/src/
  lib.rs                 # public model types and narrow re-exports
  common.rs              # SourceLocation; packed bounds/dimensions; async-reset value type
  aggregate.rs           # PackedMember(s); immutable constant-array element storage
  deserialize.rs         # replay reader for T-IR 0.3–0.5
  expression.rs          # recursive TypedExpression
  serialize.rs           # canonical-order T-IR JSON writer
  tir/
    mod.rs
    signal.rs            # memory shape, TIRSignal, TIRConstant
    equation.rs          # TIREquation
    sequence.rs          # terms, transitions, automaton, sequence/path metadata
    property.rs          # property and history guards
    module.rs            # TIRInitialValue and TIRModule
```

The data types follow this dependency order: (1) common value types and bounds; (2) aggregate metadata using the existing `q3aformal-four-state::PackedValue`; (3) expression/equation and sequence types; (4) property/module types and constructors. The writer is a separate module in the same crate. It does not parse RTL, elaborate hierarchy, lower behavior, or prove properties. The C++ serializer remains the oracle until the full T-IR corpus gate passes.

`SourceLocation`, `PackedBounds`, `PackedDimension`, and async-reset metadata should have one Rust owner in `q3aformal-model`; the later frontend can import or re-export those types. Parser-specific `Token`, `ParsedModule`, profile selection, and token-index expression spans remain in the frontend. This avoids a crate cycle and avoids a Rust AST borrowing from its own token vector. `PackedMember` and aggregate metadata can move to the shared model crate even though their C++ declarations currently live in the elaborator header.

Do not add a diagnostic taxonomy to the model crate based only on these headers. Diagnostics can be ported as a separate frontend/source-manager unit after their C++ contract is inventoried.

## Representation and resource recommendations

1. Use `Vec<T>` for source-ordered lists and `BTreeMap<String, T>` where the C++ type is `std::map`; deterministic map order is part of stable serialization and reproducible identity.
2. Use `Arc` for immutable shared constant-array tables and aggregate maps that C++ holds as `shared_ptr<const ...>`. Keep ordinary owned `Vec`/`String` for fields that C++ mutates during lowering.
3. Keep T-IR's public signal names and property names as strings for compatibility. Once the T-IR serializer and bundle reader are proven, build a compact runtime table with `SignalId`/`ExprId` indices so SAT/proof loops do not repeatedly hash or compare strings.
4. Preserve sequence transitions and equation vectors in input order. Do not replace them with hash maps or sort them to reduce memory; their order can affect deterministic query generation and witness presentation.
5. Keep source spans as integers rather than references. The C++ `ExpressionSpan` points into a `SyntaxUnit`'s token vector; a Rust self-referential AST would add lifetime and ownership hazards without improving the stable model.
6. Do not add `serde` or another crate just to make the first model port easier. If a JSON crate is considered later, review it against the self-contained product constraints and compare its exact output with the C++ canonical serializer before adoption.
7. T-IR clones and string-heavy trees may be costly. Measure parse/serialize time and peak memory on the same captured models before changing ownership. The current model and writer port makes no speedup claim.

## Semantic and compatibility hazards

- Do not replace T-IR's string `kind`, `role`, or `implication` fields with closed enums until every emitted value and old bundle reader is characterized. Development profiles can add values behind compile-time gates.
- Keep both legacy and split history guards. The header documents that the former remains for compatibility; removing them changes diagnostics and bundle reconstruction.
- Preserve original `SourceLocation` fields and path normalization rules. The serializer's source file/line/column values feed the source/model fingerprint and user-facing diagnostics.
- Keep `Q3A-TIR-0.5` as the current output version; do not reinterpret old T-IR 0.3/0.4 snapshots as 0.5. Existing corpus notes and bundles mention earlier T-IR generations.
- Preserve field omission rules (for example, empty CNF encoding and absent optional metadata), explicit JSON nulls, numeric-vs-string packed values, and the order of object fields. A generic serializer can change these without changing the logical model.
- Preserve all syntax profile IDs and their feature gates. A permissive common AST or enum must not cause a construct to be accepted by a profile that currently rejects it.

## Required gates for the model unit

1. **Passed locally:** formatting, Clippy `-D warnings`, offline tests, no unsafe code or third-party dependencies in the JSON/model crates.
2. **Passed locally:** constructors cover source coordinates, packed bounds, nested expressions, history fields, initial values, and 1/64/65/8192-bit boundaries.
3. **Partial:** two source-grounded T-IR 0.5 models round-trip byte-for-byte; full real-design corpus, development profiles, and all omission/null cases remain open.
4. **Partial:** the reader accepts tested T-IR 0.3 and 0.5 cases and numeric/hex initial values. Historical bundle fixtures, independent DRAT verification, and witness replay have not been run through the Rust reader.
5. **Open:** model-identity sensitivity to source/width/order/reset/profile/history mutations has not been tested through a Rust product identity path.
6. **Open:** no parse/serialize timing, allocation, or peak-memory comparison has been recorded.

Local code gates pass, but full-corpus, identity, bundle-proof, and performance gates remain open. No Rust product command consumes these crates yet.

After these gates, the next behavior-bearing units should be frontend parsing/preprocessing, elaboration, and RTL/SVA lowering. SAT and proof-engine ports must wait until Rust emits the same typed transition model and stable CNF/proof identity.
