# Q3AFORMAL on macOS

The macOS port targets macOS 15 on Apple silicon (arm64) and Intel (x86-64). The installed `q3aformal-sourcecheck` is a Rust command-line front door: verified Rust routes run natively, and commands not yet ported are delegated to the adjacent C++ reference executable. The standalone proof checker is Rust. Use the command line for proof and replay and an offline HTML page for waveform debugging.

## Build and package

Install the Xcode Command Line Tools, CMake 3.20 or later, and the Rust stable toolchain with Cargo. The Rust front door and proof checker build offline from the committed lockfile, so their crate dependencies must already be cached. CMake also builds the C++ reference and stages it beside the front door. Python 3 is optional and registers the Python-authored CTest checks when present. From the repository root, build for the current machine.

~~~sh
case "$(uname -m)" in
  arm64) rust_target=aarch64-apple-darwin ;;
  x86_64) rust_target=x86_64-apple-darwin ;;
  *) exit 1 ;;
esac
cargo fetch --locked --target "$rust_target" --manifest-path rust/app/Cargo.toml
cmake -S q3aformal -B q3aformal/build/macos -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_ARCHITECTURES="$(uname -m)" -DCMAKE_OSX_DEPLOYMENT_TARGET=15.0
cmake --build q3aformal/build/macos --parallel 3
ctest --test-dir q3aformal/build/macos --output-on-failure
cpack --config q3aformal/build/macos/CPackConfig.cmake -B q3aformal/dist
~~~

For a single-architecture cross-build, install the requested Rust target with `rustup target add aarch64-apple-darwin` or `rustup target add x86_64-apple-darwin`. Fetch dependencies for that target, then pass the matching `-DCMAKE_OSX_ARCHITECTURES=arm64` or `-DCMAKE_OSX_ARCHITECTURES=x86_64` in a separate build directory. Run CTest and the resulting installer on a host that can execute the target binaries.

This produces `q3aformal-macos-arm64.tar.gz` or `q3aformal-macos-x64.tar.gz`. A package downloaded from the macOS qualification workflow includes the installer and checksum manifest. With the three files in one directory, run `python3 install.py`. Use a native Python process so the architecture reported to the installer matches the machine. The default location is `~/.local/opt/q3aformal`. Choose a fresh directory with `--prefix` when testing multiple builds. The packages are development builds from the repository workflow. The R17 Preview release assets cover Windows and Linux.

For a local build, change to `q3aformal/dist` and use `shasum -a 256 <archive-name> > INSTALL_SHA256SUMS` to record the archive digest. Then run the native Rust installer from the repository root. It selects the macOS archive that matches its own architecture and verifies the recorded digest before publishing to the new installation directory.

~~~sh
"./q3aformal/build/macos/rust-target/$rust_target/release/q3aformal-install" --verify-only --assets-dir q3aformal/dist
"./q3aformal/build/macos/rust-target/$rust_target/release/q3aformal-install" \
  --assets-dir q3aformal/dist --prefix "$HOME/.local/opt/q3aformal"
~~~

## Run a proof and view the waveform

From the installation directory, run the steps below. Choose new evidence directories when repeating a run.

~~~sh
q3a=./prototype/bin/q3aformal-sourcecheck
"$q3a" --version
"$q3a" prove prototype/pdr-pipeline.q3a --evidence-dir safety-proof
"$q3a" verify-pdr prototype/pdr-pipeline.q3a --property p_safe --evidence-dir safety-proof
"$q3a" prove prototype/pdr-cover.q3a --engine pdr --property p_hit --evidence-dir cover-proof --bundle-dir cover-witness
"$q3a" --verify-bundle cover-witness --require-source-model
"$q3a" debug cover-witness > cover-witness.html
open cover-witness.html
~~~

The examples report `PROVEN` and `COVERED`. Source-required verification reports `REVALIDATED`. Use `trace view-vcd INPUT.vcd` to generate a browser view for a standalone Value Change Dump file.

The package includes the Rust front door, its adjacent C++ reference fallback, the Rust proof checker, and the Rust archive verifier. Keep the reference executable beside the front door. macOS uses the current process's physical memory footprint for the proof budget and the peak resident set size (RSS) for worker reporting. Parallel jobs apply the solver memory budget and time limit at checkpoints.
