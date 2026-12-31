# DRAT Checker Corpus Verdicts

**Recorded:** 2026-11-16  
**Checker identity:** `q3a-drat-checker-0.2`  
**Proof artifact schema:** 2  
**Checker executable SHA-256:** `85de83b2f4e8052ea200aae7e3730860e9429e9cfc7c395a023cdfc535d4c7f5`

The executable reports:

```text
Q3A_PROOF_CHECKER_ID q3a-drat-checker-0.2
Q3A_PROOF_ARTIFACT_SCHEMA 2
```

## Corpus identity

Supplementary checker evidence: [exhaustive two-variable SAT-preservation oracle](drat-sat-preservation-2026-11-19.md), [deterministic three-variable SAT-preservation sample](drat-three-variable-sat-preservation-2026-11-19.md), and [independent three-variable RUP/RAT differential](drat-rat-differential-2026-11-20.md). These provide bounded algorithmic checks but do not prove general DRAT checker correctness.

The valid query is a two-variable DIMACS formula containing all four polarity combinations, so it is unsatisfiable. The checker corpus is a focused checker-format fixture; it is not an RTL-derived proof and does not validate the soundness of the RTL frontend or induction pipeline.

| Input | SHA-256 |
|---|---|
| `model.identity.txt` | `e1ad883ce68a24fd77b6ef7f15702a4ada677141bb9a2c918ea8d06f743cb1be` |
| `valid-unsat.cnf` | `e2a52f39f818a8c7b7a4f057ae711b2f15030fe837e28612d05c5fddfaddb653` |
| `valid-unsat.q3adrat` | `806c57ebfb3e2df4b512cc7b0102336a9300aec431a0d6b3bcf7838dcf61e82a` |
| `one-literal-defect.q3adrat` | `3027436778b7b1e80851f63e1f021054d11d257a3750b914c372f1b2ab02c8da` |
| `malformed-truncated.q3adrat` | `1d3b14dae46e27b8cfae6245f12010dc71a1a5a3bea8b31563b5c8c1a24553e3` |
| `wrong-checker-id.q3adrat` | `52d1d66fee6e7f5de9f73dac500ca90515f36b17e118673eb1808528625297d1` |

## Checker results

Command form, run from the repository root:

```powershell
& .\prototype\bin\q3aformal-proofcheck.exe --check-drat `
    .\evidence\checker-corpus\valid-unsat.cnf `
    .\evidence\checker-corpus\<artifact>.q3adrat `
    --model-sha256 e1ad883ce68a24fd77b6ef7f15702a4ada677141bb9a2c918ea8d06f743cb1be `
    --query-kind checker-corpus
```

### Valid artifact

Expected and observed: accepted, exit code 0.

```text
Q3A_PROOF_CHECK ACCEPTED
Q3A_PROOF_RECORDS 3
Q3A_PROOF_CHECKER_ID q3a-drat-checker-0.2
Q3A_PROOF_MODEL_SHA256 e1ad883ce68a24fd77b6ef7f15702a4ada677141bb9a2c918ea8d06f743cb1be
Q3A_PROOF_QUERY_SHA256 e2a52f39f818a8c7b7a4f057ae711b2f15030fe837e28612d05c5fddfaddb653
```

### One-literal defect

Expected and observed: rejected, exit code 1.

```text
Q3A_PROOF_CHECK REJECTED
Q3A_PROOF_DIAGNOSTIC DRAT proof rejected: DRAT literal references an undeclared variable
```

### Truncated metadata

Expected and observed: rejected, exit code 1.

```text
Q3A_PROOF_CHECK REJECTED
Q3A_PROOF_DIAGNOSTIC truncated proof artifact metadata
```

### Wrong checker identity

Expected and observed: rejected, exit code 1.

```text
Q3A_PROOF_CHECK REJECTED
Q3A_PROOF_DIAGNOSTIC proof checker identity does not match the expected checker
```

## Reproduction

```powershell
.\prototype\tests\test_checker_corpus.ps1
```

The regression also checks checker ID/schema and the case outcomes. This compact corpus records T023's required verdicts; broader independently authored proof vectors, structural review, and soundness review remain open under T019.
