# Rust Port Decisions

These decisions are proposed working assumptions, not accepted ADRs. Review them at migration checkpoints; once accepted, record the acceptance date and keep superseding decisions as new numbered ADRs rather than rewriting accepted history.

## ADR-001: Pure Rust release with the original retained as reference

Status: proposed  
Context: The owner requested conversion of all Q3AFORMAL to Rust. The existing C++ implementation is needed as a behavioral reference until the replacement is qualified.  
Decision: The final release path is a Rust implementation. Keep C++ sources and reference fixtures in the repository for provenance and differential checks; do not ship or invoke the C++ implementation after cutover.  
Consequences: The Rust application must own every shipped function, including parsing, elaboration, lowering, SAT/proof, evidence handling, CLI, GUI behavior, resource control, and packaging support.

## ADR-002: Preserve public semantics and historical evidence

Status: proposed  
Context: Q3AFORMAL consumes project manifests and emits proofs, counterexamples, bundles, traces, and machine-readable CLI outcomes.  
Decision: Preserve supported commands, semantic-profile behavior, exit/status meanings, source diagnostics where part of the interface, and readers for existing manifest, bundle, trace, and proof formats. Internal build identities and solver encodings may change only with explicit version/fingerprint handling; every accepted proof must remain independently checkable.  
Consequences: A Rust/C++ output mismatch is a port issue until explained. Historical bundle coverage must be listed separately when evidence predates a current fingerprint.

## ADR-003: Keep the formal engine and GUI dependency boundary

Status: proposed  
Context: `Q3AFORMAL_SPECIFICATION.md` requires Q3A-owned formal engines, proof checking, trace handling, and OS-native or Q3A-owned GUI implementation.  
Decision: Do not add third-party EDA/formal engines, SAT/SMT solvers, waveform tools, or GUI frameworks. Prefer the Rust standard library and direct OS APIs. Any other crate must be reviewed against the specification before adoption.  
Consequences: The prover and DRAT checker remain separate implementations. Win32 FFI, if used, is isolated behind a narrow platform boundary and does not enter the formal core.

## ADR-004: Preserve current platform and debugger scope

Status: proposed  
Context: Current delivery targets Windows x64, Ubuntu 24.04 x86-64, and macOS 15 on Apple silicon and Intel. The native debugger is Windows-only; Linux/macOS use offline HTML debugging.  
Decision: Preserve these targets and current debugger behavior during migration. Do not add a new cross-platform GUI as part of the port.  
Consequences: Each target needs a release build and install test; Windows key bindings, resizable panes, project tree, waveform behavior, and read-only source preview remain acceptance requirements.

## ADR-005: Port product and delivery code; retain the old harness as an oracle

Status: proposed  
Context: The repository contains PowerShell and Python build, installer, packaging, test, and benchmark tools in addition to the C++ application. Rewriting every old test before Rust gates exist would remove the strongest independent oracle.  
Decision: Port shipped application code and delivery/build/install functions to Rust. Keep current test scripts, source vectors, documents, and C++ implementation as reference material until equivalent Rust checks exist; then decide whether any reference harness can be retired.  
Consequences: The release product is pure Rust at cutover even though reference material remains in other languages in the source repository.

## ADR-006: Equivalence precedes optimization

Status: proposed  
Context: C++ already contains custom memory and solver optimizations, and a formal checker requires sound proofs as well as matching CLI behavior.  
Decision: First port each subsystem without behavioral changes; optimize only after its parity gate passes. Measure runtime, peak memory, and package size on the same host and workload. Carry the 42-transition/95-second CAN FD workload as an explicit performance gate.  
Consequences: No speed claim is accepted without a measured comparison and independently checked proof/evidence.

## ADR-007: Wave checkpoints and cutover

Status: proposed  
Context: The migration spans independent but dependency-ordered components and multiple platforms.  
Decision: Stop at each completed wave for review. Keep the original C++ release path until all waves, proof/evidence gates, platform tests, and performance gates pass; cut over only after an explicit final review.  
Consequences: No wave is considered complete based only on a successful compile or a narrow smoke case.
