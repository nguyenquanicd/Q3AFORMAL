# App replay

Build: `rust/app/target/debug/q3aformal-sourcecheck.exe`

Passed: 17/17

Fallback rate: 23.5% (4/17 cases answered by the original)

Product-interface breakdown: 3 of the 7 original CLI cases execute natively in Rust; 4 still fall back to C++ (57.1%).

The other 10 cases exercise the Rust-only `--sat-dimacs` diagnostic harness. That harness is not a shipped Q3AFORMAL command, so those cases do not count as product CLI parity.

Every case matches.
