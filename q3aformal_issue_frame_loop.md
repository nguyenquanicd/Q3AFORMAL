# Q3AFORMAL issue report: exponential blow-up of `if`-without-`else` in unrolled loops

## Summary
| # | Issue | Owner | Status |
|---|---|---|---|
| 1 | Procedural loop with an `if` (no `else`) that updates an accumulator grows exponentially during unrolling; rejected as "expanded procedural loop expression exceeds the size limit" | **q3aformal (tool bug)** | Confirmed by minimal repro |

- **Tool/profile:** `q3aformal dev-prove-events`, profile `Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT`
- **Tool build:** version `development`, source commit `0523031d8a9da2601708a848439ce5eff1f47d5e` (dirty), Darwin arm64
- **Not an RTL counterexample:** the tool rejected the design before proving or disproving anything.

---

## Issue 1 — q3aformal: exponential expression growth for `if`-without-`else` in a loop

### Observed error
From `formal/targets/frame/formal/reports/logs/prp_feat_002_01.01_cover_search.q3a.log`:

```text
Q3A_EVENT_ERROR src/m_vlsit_i2s_frame.sv:321:5: expanded procedural loop expression exceeds the size limit
```

Source (`/Users/nguyendactam/Git_repo/022_APB_I2S/rtl/m_vlsit_i2s_frame.sv`, lines 319-326):

```systemverilog
  always_comb begin : p_com_words
    w_en_cnt = 6'd0;
    for (int idx = 0; idx < 32; idx++) begin          // line 321
      if (w_mask_nx[idx] && (idx < w_nslot))
        w_en_cnt = w_en_cnt + 6'd1;
    end
    w_words = w_pack ? ((w_en_cnt + 6'd1) >> 1) : w_en_cnt;
  end
```

### Root cause
This is **not** a real size problem. Thirty-two dependent 6-bit additions make a small circuit. The cause is how the front end turns an `if` with no `else` into an expression:

```text
q_next = cond ? (q + 1) : q        // q appears twice
```

The front end copies `q` as a tree instead of sharing one node. Each iteration therefore doubles the expression size, about 2^N in total. A ternary written directly puts `q` in the expression only once, so it does not blow up.

### Minimal reproduction
Test module (N iterations):

```systemverilog
module t (input logic clk, input logic [31:0] m, input logic [5:0] n, output logic [5:0] c);
  logic [5:0] q;
  always_comb begin
    q = 6'd0;
    for (int idx = 0; idx < N; idx++) begin
      <BODY>
    end
  end
  always_ff @(posedge clk) c <= q;
  p_ok: assert property (@(posedge clk) c <= 6'd32);
endmodule
```

```text
Q3AFORMAL_PROJECT 2
top t
source systemverilog "t.sv"
option profile Q3A-FREE-EVENT-MASK-SYNTHESIS-DEVELOPMENT
```

Command: `q3aformal dev-prove-events t.q3a --property p_ok --output-dir out --max-depth 4 --timeout-ms 60000`

| `<BODY>` | N | Result | Peak RSS |
|---|---|---|---|
| `q = q + ((m[idx] && (idx < n)) ? 6'd1 : 6'd0);` | **32** | elaborates and runs | 8 MB |
| `if (m[idx] && (idx < n)) q = q + 6'd1;` | 8 | elaborates and runs | 19 MB |
| same | 9 | elaborates and runs | 34 MB |
| same | 10 | elaborates and runs | 62 MB |
| same | 11 | elaborates and runs | 117 MB |
| same | **12** | **REJECTED — size limit** | — |
| `if (m[idx]) q = q + 6'd1;` | 12 | elaborates and runs | 60 MB |
| same | **13** | **REJECTED — size limit** | — |

The two loop bodies mean exactly the same thing. Peak memory roughly doubles with each extra iteration of the `if` form, which confirms the exponential growth. (`FAIL` in these runs is expected: the placeholder register `c` has no reset. It does not affect the finding.)

### Requested tool fix
- Share common subexpressions (hash-consing / DAG) when merging the branches of an `if`/`case` without `else` during procedural loop unrolling, and measure the size limit on the shared DAG, not the expanded tree.
- Optionally, report the limit value and the reached size in the error, and add a user option to change the limit.

### RTL workaround (one line, same behavior)
Verified on a copy of the frame project: with this change the loop error goes away.

```systemverilog
    for (int idx = 0; idx < 32; idx++) begin
      w_en_cnt = w_en_cnt + ((w_mask_nx[idx] && (idx < w_nslot)) ? 6'd1 : 6'd0);
    end
```

You do not need an adder tree or a generate-based popcount. Any RTL change still needs approval from the RTL owner.

---
