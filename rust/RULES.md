# Port rules

Behavior the port must keep exactly, learned from corrections. Every agent prompt rust-anything writes includes these rules. Edit them by hand, or add one with `rust-anything rules --add`.

- Preserve the C++ reference behavior and externally visible status, output, and rejection semantics for every input class that the Rust path claims to support; keep unsupported classes on the C++ fallback.
- Report elaboration only after the Rust path has constructed a complete model for the accepted subset; never present parsing or partial lowering as a formal proof result.
- Do not modify user RTL to make the Rust port pass; change Q3AFORMAL implementation and record suspected DUT defects separately.
- Keep the proof checker algorithmically independent from the prover and preserve the existing soundness and evidence-validation requirements.
- Every new Rust-native input class must have a frozen C++ oracle fixture or an equivalent byte-for-byte differential check, plus explicit rejection coverage outside the class.
