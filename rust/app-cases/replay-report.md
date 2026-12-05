# Q3AFORMAL Rust front-door replay

## Saved app replay

- Build: `rust/app/target/debug/q3aformal-sourcecheck.exe`
- Rust Anything replay: **18/18 passed**.
- Fallback: **1/18 (5.6%)**, only `elaborate-pdr-pipeline` delegates to the C++ reference.
- Saved product CLI cases: **7/8 native Rust**. Ten additional cases exercise the Rust-only `--sat-dimacs` diagnostic and do not count as shipped product functionality.

## Source-manager comparisons

- Project-local nested filelist fixture: exact C++ match for source order, `-f`/`-F`, `+incdir+`, `+define+`, active include, and `Q3A_INPUT_ID 1` digest.
- Local library fixture: exact C++ match for a module selected from `-y` with explicit extension priority `.sv` before `.v`; output digest `2b5731e07ddc5e9220ee2f31e255663217aae758ff3cefec4e9c471074205f57`.
- External source-root fixture: exact C++ match for nested external `-F`, external `+incdir+`, `-y`, `+libext+.sv`, active header includes and C++ virtual path identities; output digest `9314e8192a60c4de3d4f8b65945ac9459a0b95e5b0905a2d26224b9afaa9d136`.
- `rust/source-manager`: **16/16 tests passed**. `rust/app`: **1/1 test passed**. App build, Clippy with warnings denied, and format checks passed.

These source-manager fixtures are crate tests and direct frozen-C++ comparisons; they are not additional saved app replay cases.

## Limits

The Rust source manager retains exact filelist snapshots and resolves library sources only for module dependencies represented by the supported Rust module-body parser. Rust bundle capture/reopen/verification does not yet consume the snapshots. The front door does not produce an RTL/SVA model or formal proof. No resource, speed or package-size improvement is claimed.
