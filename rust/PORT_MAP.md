# Port map: Q3AFORMAL

> **Scope warning:** this generated map currently detects only six source-manager, script,
> checker, benchmark, and specification folders; it does not inventory the C++17 frontend,
> lowering, SAT/PDR, replay, GUI, or packaging implementation. Its “0 of 6” count is not a
> whole-product Rust-port percentage. The manual migration plan and subsystem inventory are in
> [MAP.md](MAP.md) and [PORT_PLAN.md](PORT_PLAN.md). Hand-written Rust crates do not appear here
> because the detector only tracks Rust Anything bridge units.

0 of 6 units have a Rust port.

## Ports

None yet: `rust-anything bridge` starts one.

## Not ported yet

In the order `analyze` suggests.

| Unit | Status | Lines | Exports | Readiness |
| --- | --- | ---: | ---: | ---: |
| `q3aformal/prototype/source/source_manager/` | ready | 132 | 1 | 57 |
| `q3aformal/scripts/` | caution | 270 | 5 | 61 |
| `q3aformal/specs/005-phase3-profile-expansion/` | caution | 5281 | 117 | 0 |
| `q3aformal/specs/004-phase2-subsystem/` | caution | 1870 | 21 | 0 |
| `q3aformal/prototype/checker/` | ready | 26 | 0 | 92 |
| `q3aformal/prototype/benchmark/` | blocked | 2016 | 16 | 0 |

1 of these units has no port on purpose (1 blocked, 0 kept in the original), so 5 units are left to port:

- `q3aformal/prototype/benchmark/`: blocked, Uses dynamic code (eval, code built at runtime or computed imports)

Regenerate with `rust-anything map "C:\HQuan\102_MyGithub\Q3AFORMAL" --write`. Commit this file: when the original changes upstream, the next map marks every port whose recording it outdated.
