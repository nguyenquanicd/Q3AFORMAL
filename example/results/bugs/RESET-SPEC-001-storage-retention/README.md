# RESET-SPEC-001 — Reset retains the read-data array

**Classification.** Specification/implementation discrepancy if REQ-RESET-001's “clear all state” includes stored data. The control state and output contract passed the checked reset-flush invariant. The replayed witness shows no protocol-visible leakage.

| Global step | Observed event |
|---:|---|
| 12 | The read-data array writes `0xffffffff` to entry 0 on a clock edge. |
| 13 | Reset asserts between clock edges. |
| 14 | At the first released clock sample, all 25 interface outputs are zero and both ROBs are empty. Entry 0 still holds `0xffffffff`. |

Q3AFORMAL returned `FAIL` for the literal array-clearing assertion and `REVALIDATED` from the frozen source. The final assumption boundary was closed. For a reproducible native trace, use the Event Mask development executable with these inputs and retained waveform directory.

```text
q3aformal-sourcecheck dev-verify-events inputs/axi2tlul-reset-and-d-response.q3a --property as_literal_reset_clears_written_storage --evidence-dir waveforms
q3aformal-sourcecheck dev-gui-events inputs/axi2tlul-reset-and-d-response.q3a --property as_literal_reset_clears_written_storage --evidence-dir waveforms
```

The specification owner can describe reset as clearing validity/control state and discarding in-flight transactions if data retention is intended. A requirement to erase payload storage would need an explicit clearing mechanism and a completion contract, including the SRAM implementation. RTL and specification source files were preserved.
