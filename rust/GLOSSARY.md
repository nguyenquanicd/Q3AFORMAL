# Q3AFORMAL Rust Port Glossary

Rust type/module names below are candidates for the design review, not settled API names.

| Term | Meaning in Q3AFORMAL | Candidate Rust representation |
|---|---|---|
| RTL | Register-transfer level description of hardware | `frontend` modules and an elaborated transition model |
| Lexer | Scanner that converts source bytes into tokens while retaining source locations | `q3aformal_frontend::tokenize` and `Token` |
| SVA | SystemVerilog Assertions used to describe temporal properties | Parsed property AST and typed temporal operators |
| T-IR | Transition Intermediate Representation consumed by the formal engines | `TransitionModel` with signal, equation, clock, and initial-state IDs |
| Four-state value | Packed logic carrying 0, 1, X, or Z semantics | `FourStateWord` plus explicit width and signedness |
| SAT | Boolean satisfiability problem solved by the owned Boolean engine | `sat` crate with variable/clause IDs and checked limits |
| BMC | Bounded Model Checking over a finite transition horizon | `bmc` module that emits and checks bounded queries and witnesses |
| k-induction | Base and inductive-step proof method at depth k | `induction` module with separately checked obligations |
| PDR | Property Directed Reachability proof method | `pdr` module with invariant and obligation state |
| DRAT | Deletion Resolution Asymmetric Tautology proof format for UNSAT certificates | Standalone `proof-checker` crate; no prover implementation reuse |
| VCD | Value Change Dump waveform format | Owned `trace` reader/writer preserving declared widths and values |
| Bundle | Versioned result directory containing model identity, run metadata, and proof/witness evidence | `bundle` crate with schema-versioned readers and writers |
| Fallback rate | Share of recorded app cases still handled by the original implementation during migration | Migration metric; must reach zero before cutover |
| Q3A | Product name prefix; no expansion is specified by the owner | Keep `Q3A` unchanged |
