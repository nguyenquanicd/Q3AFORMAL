# Q3AFORMAL Rust front-door replay

## Saved app replay

- Build: `rust/app/target/debug/q3aformal-sourcecheck.exe`
- Rust Anything replay: **18/18 passed**.
- Fallback: **1/18 (5.6%)**, only `elaborate-pdr-pipeline` delegates to the C++ reference.
- Saved product CLI cases: **7/8 native Rust**. Ten additional cases exercise the Rust-only `--sat-dimacs` diagnostic and do not count as shipped product functionality.

## Source-manager comparisons

- Nested filelist fixture: exact C++ match for the ordered source set, nested `-f`/`-F`, `+incdir+`, `+define+`, active header inclusion, and `Q3A_INPUT_ID 1` digest (`852bf250dfcb4e9e326abd61d10f31e58d3cbf16d9661cac4d9ca64934e942b8`).
- Declared external source-root fixture: direct Rust CLI output matches the frozen C++ executable byte-for-byte, including a source-relative header include, `q3a_external/0/...` identity mapping, and digest (`feacf88bc5e8acfd4c489221e581d8846c43262052075b247aa4afcbcd7d3519`). This fixture is covered by a source-manager unit test but is not yet registered as a saved app case.
- `rust/source-manager`: **13/13 tests passed**. `rust/frontend`: **50/50**. `rust/app`: **1/1**.
- Clippy with warnings denied, `cargo fmt --check`, and the app build passed.

## Limits

This replay establishes only the saved CLI cases and listed parse fixtures. `properties --json` reports a narrow property inventory; it does not lower or prove RTL/SVA. External `include_dir` selection, external-root filelists, `-y`/`+libext` library discovery, proof commands, GUI, packaging, and semantic elaboration remain unported or delegated. No speed, memory, binary-size, or formal-proof improvement is claimed.
