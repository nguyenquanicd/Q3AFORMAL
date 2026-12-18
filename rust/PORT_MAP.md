# Port map: Q3AFORMAL

0 of 6 units have a Rust port.

## Ports

None yet: `rust-anything bridge` starts one.

## Not ported yet

In the order `analyze` suggests.

| Unit | Status | Lines | Exports | Readiness |
| --- | --- | ---: | ---: | ---: |
| `q3aformal/scripts/` | caution | 297 | 5 | 60 |
| `q3aformal/prototype/source/source_manager/` | caution | 187 | 1 | 41 |
| `q3aformal/specs/005-phase3-profile-expansion/` | caution | 5281 | 117 | 0 |
| `q3aformal/specs/004-phase2-subsystem/` | caution | 1870 | 21 | 0 |
| `q3aformal/prototype/checker/` | ready | 42 | 0 | 83 |
| `q3aformal/prototype/benchmark/` | blocked | 2046 | 16 | 0 |

1 of these unit has no port on purpose (1 blocked, 0 kept in the original), so 5 units are left to port:

- `q3aformal/prototype/benchmark/`: blocked, Uses dynamic code (eval, code built at runtime or computed imports)

Regenerate with `rust-anything map --write`. Commit this file: when the original changes upstream, the next map marks every port whose recording it outdated.
