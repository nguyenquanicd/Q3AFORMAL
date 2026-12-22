# Q3AFORMAL on Linux

## Scope

The initial Linux build targets Ubuntu 24.04 x86-64. It reuses the SystemVerilog frontend, transition model, formal engines, Deletion Resolution Asymmetric Tautology (DRAT) checker, trace formats, and accepted R16 source fixtures. Linux build identities include the compiler and source digests. Source-required verification is the appropriate way to reopen a compatible archived result.

The installed `q3aformal-sourcecheck` is the Rust command-line front door. Commands with a verified Rust implementation run natively; other commands are delegated to the adjacent `q3aformal-sourcecheck-reference` C++ executable while the migration is in progress. `q3aformal-proofcheck` is Rust. Offline Hypertext Markup Language (HTML) debugging remains available, and the graphical Windows workbench stays in the Windows package. Linux uses kernel SHA-256 through the kernel cryptographic socket interface (`AF_ALG`), a mounted proc filesystem for executable identity and memory accounting, and an output filesystem that supports atomic no-replace rename. Worker memory limits use address-space limits and process data accounting, and the worker peak metric is resident memory.

## Build and validate

Use CMake 3.20 or later, a C++17 compiler, and the Rust stable toolchain with Cargo. The Rust front door and proof checker build offline from the committed lockfile, so their crate dependencies must already be cached. CMake also builds the C++ reference binary and places it beside the Rust front door. Python 3 is optional and registers the Python-authored CTest checks when present. Run these commands from the repository root.

~~~sh
cargo fetch --locked --target x86_64-unknown-linux-gnu --manifest-path rust/app/Cargo.toml
cmake -S q3aformal -B q3aformal/build/linux -DCMAKE_BUILD_TYPE=Release -DQ3A_BUILD_DEVELOPMENT_PROFILES=OFF
cmake --build q3aformal/build/linux --parallel 2
ctest --test-dir q3aformal/build/linux --output-on-failure
cpack --config q3aformal/build/linux/CPackConfig.cmake -B q3aformal/dist
~~~

To prepare an offline installer directory for both platforms, place the accepted Windows R16 ZIP beside the Linux archive. Check the Windows ZIP against the published R16 checksum and generate the installer manifest from the authenticated assets.

~~~sh
(
  cd q3aformal/dist
  sha256sum q3aformal-linux-x64.tar.gz q3aformal-windows-x64-development-preview-r16.zip > INSTALL_SHA256SUMS
)
./q3aformal/build/linux/rust-target/x86_64-unknown-linux-gnu/release/q3aformal-install --verify-only --assets-dir q3aformal/dist
./q3aformal/build/linux/rust-target/x86_64-unknown-linux-gnu/release/q3aformal-install \
  --assets-dir q3aformal/dist --prefix "$HOME/.local/opt/q3aformal"
~~~

The Rust installer selects the Linux x86-64 archive, checks its digest against `INSTALL_SHA256SUMS`, and installs it into a new directory. Run `cargo fetch` while online to prepare the dependency cache for later offline builds. The Python installer remains available for older release files and accepts the same `--prefix` option. The package includes the Rust front door, its C++ reference fallback, the Rust proof checker and installer, and the existing RTL and project examples. Keep the reference executable beside the front door. Targets with other CPU architectures or older system libraries need qualification before distribution. The prebuilt package uses the GNU C and C++ runtimes for the reference executable.

## Run a proof

From the extracted package or installation directory, run the bundled example with a fresh evidence directory.

~~~sh
q3a=./prototype/bin/q3aformal-sourcecheck
"$q3a" --version
"$q3a" prove prototype/pdr-pipeline.q3a --evidence-dir safety-proof
"$q3a" verify-pdr prototype/pdr-pipeline.q3a --property p_safe --evidence-dir safety-proof
"$q3a" prove prototype/pdr-cover.q3a --engine pdr --property p_hit --evidence-dir cover-proof --bundle-dir witness
"$q3a" --verify-bundle witness --require-source-model
"$q3a" debug witness > witness.html
~~~

Open the generated HTML file in a browser for offline waveform and source inspection. Use `trace view-vcd` to view a standalone Value Change Dump (VCD) file.

## Linux port plan

| Work item | Acceptance evidence |
| --- | --- |
| Introduce Linux file, process, cancellation, SHA-256 and memory adapters | Build both executables from the existing C++ source and run a checked proof, standalone DRAT check, source replay and budget control. |
| Port subsystem and extended commands | Reuse the frozen Phase 2 transport workloads and Phase 3 source fixtures to exercise composition, parallel checkpointing, equivalence, four-state logic and liveness. |
| Package and select by platform | Build the Linux archive, use the accepted Windows archive, verify both checksums, and exercise automatic selection on each OS. |
| Record compatibility | Compare reproducible model and query identities with available Windows evidence. Qualify Linux-specific benchmarks on an identified host before claiming Linux performance acceptance. |

## Validation

The earlier C++ baseline build passed the command-line regression on Ubuntu 24.04 x86-64 under Windows Subsystem for Linux (WSL), using GNU Compiler Collection (GCC) 13.3.0 and `-O1 -DNDEBUG`. The regression exercises Property Directed Reachability (PDR), standalone proof checking, source replay, waveform export, cancellation, memory reserve, all five frozen subsystem workloads, and representative exact-memory, multi-clock, four-state and liveness cases. The Rust front door now preserves this command surface through native routes plus the adjacent C++ reference; full Rust semantic coverage is still in progress.

The installer selected and installed the correct package on Windows and Linux. For the bundled pipeline, the three PDR query files in Conjunctive Normal Form (CNF) matched the Windows R16 output byte for byte. Linux also recompiled the archived source and replayed a cover witness produced on Windows.

Broader Linux distribution and performance qualification remains open. Available memory is constrained by both host `MemAvailable` and readable finite cgroup v2 quotas, including ancestor limits. Run records expose whether the host measurement, cgroup v2, or both supplied the available-memory figure. If cgroup metadata cannot be read, the tool reports and falls back to host memory; deployments can still set `Q3A_MEMORY_LIMIT_MIB` and an appropriate worker limit for parallel jobs.
