# AXI2TLUL Bridge — Q3AFORMAL Formal Verification Report

**Report date:** 2026-11-29  
**Specification:** `design/AXI2TLUL_Bridge_Design_Specification.md`, supplied refreshed copy  
**Active plan:** Revision 0.4 live-input review draft; G0 sign-off applies only to the archived snapshot in `example/archive/g0-approved-20261129/`.
**RTL edits in this task:** None. The selected live source was synchronized into `example/design/rtl/` and all 10 RTL SHA-256 hashes match. The live specification copy hash also matches its source. The prior G0 inputs/runs remain archived and are not overwritten. See `LIVE_INPUT_SYNC_RECORD.json` and `LIVE_SOURCE_REVIEW.md`.

## Executive result

The live AXI2TLUL RTL now runs under the event-mask synthesis development profile. The first evidence run uses the version 2 manifest with `initial_reset i_rst_n_main active_low` and development build `083e943b088fb82e8e1bf9599c243e9d12908f5997b812f8936172e0d420b339`. The three AXI input hold assumptions are enabled. This establishes partial results for arbiter mode 0 at 32 bits. Transaction, ordering, error, and other configuration sign-off remains open.

| Property | Result | Retained evidence |
|---|---|---|
| `u_sva.as_tl_a_valid_stable` | `PROVEN`, `PROOF_REVALIDATED`; the independent DRAT checker accepted initiation, consecution, and safety | [PDR certificate](../results/runs/axi2tlul-live-eventmask-20261129/initial-reset-final/proof-tl-a-valid-stable/) |
| `u_sva.c_axi_ar_accept` | `COVERED` at global step 2 and `REVALIDATED`. Reset was asserted at frame 0. | [Native waveform and event schedule](../results/runs/axi2tlul-live-eventmask-20261129/initial-reset-final/cover-axi-ar-accept-frames2/) |

The first evidence snapshot identifies its source set by SHA-256 `fd415511d9ff763ea2d54d9ed520b1895a5afc68fa8683b6f31010b315142d4f`. Subsequent verification source changes produce a different hash. The [matching input snapshot](../results/runs/axi2tlul-live-eventmask-20261129/initial-reset-final/inputs/) contains the manifest and all 12 source files. Their hashes match the certificate configuration. Proof and waveform replay passed again from that snapshot.

Bản RTL live đã chạy được với profile development. Property giữ ổn định TL A VALID đã được chứng minh và kiểm tra chứng thư độc lập. Cover bắt tay AXI AR đạt ở bước 2 sau khi bắt đầu với reset assert. Các kết quả này mới áp dụng cho một phần của cấu hình 32 bit, arbiter mode 0.

## Orphan responses before the first AXI transaction

A verification-only monitor records whether any AXI AR, AW, or W handshake has occurred in the current reset epoch. The first checks target channel D while no such handshake has occurred. They run with the three AXI hold assumptions and allow a TileLink response without a preceding request to exercise error handling.

| Property | Result |
|---|---|
| `as_empty_epoch_no_spurious_orphan` | `PROVEN` and `PROOF_REVALIDATED`. The independent DRAT checker accepted all three obligations. |
| `as_empty_epoch_orphan_event` | PDR reached the search query limit. Bounded search returned `BOUNDED_INCOMPLETE` with nine global frames. |
| `as_empty_epoch_orphan_no_completion` | PDR reached the search query limit. Bounded search returned `BOUNDED_INCOMPLETE` with nine global frames. |
| `c_empty_epoch_adjacent_orphans` | `COVERED` at global step 10. The separate replay returned `REVALIDATED`. The waveform shows adjacent D handshakes, the corresponding adjacent cycles of the orphan event, then the event clearing. |

These checks cover an empty reset epoch. A separate run below covers an unmatched tag while a read is outstanding. The next section records the stale reply scenario across reset. No counterexample was produced by these runs. The [run directory](../results/runs/axi2tlul-live-eventmask-20261129/empty-epoch-orphan/) contains the exact inputs, JSON results, DRAT certificates and checker logs, and the native `.q3t` waveform with its event schedule.

Monitor mới kiểm tra phản hồi orphan trước giao dịch AXI đầu tiên sau reset. Đã chứng minh không phát xung orphan giả khi không có bắt tay D. Waveform đã replay xác nhận hai bắt tay D liên tiếp tạo hai chu kỳ orphan liên tiếp rồi hạ xung. Hai assertion còn lại đã chạm giới hạn truy vấn PDR.

## Stale TileLink response across reset

The verification monitor saves the source tag of an accepted A-channel request. It then matches a response with that tag and the corresponding opcode after a sampled reset and release, before the bridge accepts new AXI traffic. The assertion checks for an orphan event without a bad-response event or an immediate AXI R or B completion. A monitor with asynchronous reset cancels the event expectation if reset reasserts before the observation edge. Without that cancellation, a replayed candidate showed the DUT correctly clearing the orphan event during a reset between clock edges.

| Cover | A request at step 6 | D response at step 9 | Result |
|---|---|---|---|
| `c_stale_read_after_reset` | Get, tag 0 | AccessAckData, tag 0 | `COVERED` and `REVALIDATED` at step 10 |
| `c_stale_write_after_reset` | PutPartialData, tag 4 | AccessAck, tag 4 | `COVERED` and `REVALIDATED` at step 10 |

Both witnesses show reset at step 7 and release at step 8. At step 10 only the orphan event is high among the checked event and completion signals. Bounded checking of `as_stale_d_after_reset` returned `BOUNDED_INCOMPLETE` with 17 global frames. The unbounded PDR run stopped at the 90-second wall-time limit during search. It emitted no proof certificate. These runs exercise the fixed sample sequence with no new AXI acceptance through the stale D handshake. Other stale response timings and delayed AXI completion after the dropped response remain outside this evidence.

The [run directory](../results/runs/axi2tlul-live-eventmask-20261129/stale-response-reset-aware/) contains the native waveforms, event schedules, selected waveform windows, and the source snapshot used for replay. The [earlier waveform](../results/runs/axi2tlul-live-eventmask-20261129/stale-response/as_stale_d_after_reset/) records why the assertion needed to account for an asynchronous reset between samples.

## Orphan response while a read is outstanding

The monitor observes one aligned, full-width, single-beat AXI read accepted after reset. It saves the AXI ID and the source tag from the accepted TileLink Get. While no other AXI transaction has been accepted, the monitor permits a mismatched D tag as fault injection. It checks the next-sample orphan event, absence of premature R or B VALID while the original read is outstanding, and the ID, data, OKAY response and RLAST when a clean matching D response reaches AXI.

Both the orphan-event cover and the recovery cover reached step 8 in the short run and step 14 in the deeper run. Separate source replay passed on all four witnesses. In the deeper recovery waveform, Get tag 0 handshakes at step 11. D tag 7 handshakes at step 12. The bridge asserts the orphan event at step 13 and accepts the correct D response on tag 0. At step 14, AXI accepts the original ID 1 with data `0xffffffff`, OKAY and RLAST. The three bounded assertions returned `BOUNDED_INCOMPLETE` within nine global frames. All three searches with a 15-frame bound timed out after 45 seconds. PDR returned `INCONCLUSIVE` for the orphan event assertion at maximum depth 24 and produced no certificate. This evidence is scoped to a single read, with no simultaneous read/write traffic or longer burst.

The [run directory](../results/runs/axi2tlul-live-eventmask-20261129/orphan-with-live-read/) contains the witnesses, replay results, waveform windows, and exact source snapshot. General orphan handling across multiple allocated slots and recovery while a write is outstanding remain open.

## TileLink tag lifetime under a legal device

The [legal-device manifest](../axi2tlul-tag-legal.q3a) enables a per-tag monitor while the fault-injection manifest leaves it disabled. The monitor records accepted A requests and completes an entry on the matching D handshake. DVALID is allowed only for a pending tag with the expected response opcode. Response timing and order are otherwise free. If a D response completes the old request on the same edge as an A request with that tag, the monitor leaves the new request pending.

| Check | Result |
|---|---|
| Concurrent read and write requests | `COVERED` and `REVALIDATED`. A accepts read tag 0 at step 6 and write tag 4 at step 7. Both are pending at step 8. |
| Reuse after D retirement | `COVERED` and `REVALIDATED`. A accepts write tag 4 at step 5, D completes it at step 6, and A accepts tag 4 again at step 8. |
| Tag encoding and uniqueness while pending | `BOUNDED_INCOMPLETE` at nine global frames. PDR returned `INCONCLUSIVE` for both checks. |
| No orphan or bad-response event for a legal D response | `BOUNDED_INCOMPLETE` at nine global frames. PDR stopped after 45 seconds. |

The two covers finish at a sample that does not open a new AXI input hold obligation. Earlier candidate traces with an open hold obligation are retained. The accepted covers replayed from the saved input snapshot. This run exercises the interface lifetime through the D handshake. It leaves internal slot retirement, AXI response ordering, and capacity proofs open. No proof certificate was emitted.

The [run directory](../results/runs/axi2tlul-live-eventmask-20261129/tag-lifecycle/final/) contains the source snapshot, native waveforms, selected waveform windows, separate replay output, and assertion logs.

## TileLink tag capacity and resumption

The legal-device manifest uses the tag bitmap to identify when all four read tags or all four write tags have pending TileLink requests. The two capacity assertions prevent another A handshake in the full direction on an edge with no matching direction D completion. The four covers require a legal, aligned, full-width, single-beat AXI address handshake while full. The resumption covers also require a later D completion while still full and a subsequent A handshake with the exact completed tag.

| Direction | Full capacity with a new AXI address | D completes a tag at full capacity | A reuses the same tag |
|---|---|---|---|
| Read | Step 10 | Step 11, tag 3 | Step 13, tag 3 |
| Write | Step 10 | Step 11, tag 4 | Step 13, tag 4 |

All four covers returned `COVERED` and were independently replayed against the saved input snapshot. Both capacity assertions returned `BOUNDED_INCOMPLETE` over 11 global frames and `INCONCLUSIVE` in PDR at a maximum depth of 24. These results measure live TileLink requests at the interface. They leave internal slot allocation and retirement, exact attribution of the resumed request to the extra AXI address, and proof for other parameter sets open.

The [capacity run](../results/runs/axi2tlul-live-eventmask-20261129/tag-capacity/legal-waiters/) contains the input snapshot, waveform windows, native traces, separate replay responses, and assertion logs.

## AXI read ordering under reversed TileLink responses

The [read-order manifest](../axi2tlul-read-order.q3a) adds a monitor to the legal-device environment. It records two aligned single-beat reads from an empty reset epoch. It matches each TileLink Get by its distinct address, then records data from clean D responses in reverse request order. The assertions check AXI R data, ID, response, and RLAST when RVALID is asserted in that scenario. The equal-ID assertion requires AXI to return the earlier request first.

| Scenario | TileLink D | AXI R |
|---|---|---|
| Same ID (1) | Later request at step 6, earlier request at step 7 | Earlier data `0x00000001` at step 8, later data `0xffffffff` at step 10 |
| Distinct IDs (1 then 0) | Later request at step 7, earlier request at step 9 | Later ID 0 at step 8, earlier ID 1 at step 10 |

Both covers were `COVERED` at step 11 and `REVALIDATED` from the archived inputs. Both assertions returned `BOUNDED_INCOMPLETE` over nine global frames and `INCONCLUSIVE` in PDR. The deeper search results are preserved with the [waveforms and input snapshot](../results/runs/axi2tlul-live-eventmask-20261129/read-order/).

The monitor covers two single-beat reads with no unrelated accepted traffic in the monitored epoch. Write response order, multi-beat ordering, longer queues, and eventual retirement under externally supplied progress remain open.

## Aligned INCR read burst accounting

The [read-burst manifest](../axi2tlul-read-burst.q3a) enables a monitor for a single outstanding aligned, full-width INCR read that does not cross 4 KiB. The monitor derives the beat budget from ARLEN, advances the expected Get address for each A handshake, and counts accepted D and R beats. The assertions check the Get request count, opcode, size and address, and that AXI neither exceeds the response count nor exceeds the requested length. They also check RID and exact RLAST position.

| Burst | AR accepted | Gets | AXI R |
|---|---|---|---|
| 4 beats | Step 4 | Steps 5 through 8 | Steps 7 through 10 |
| 8 beats | Step 7 | Steps 8 through 15 | Steps 10 through 17 |

Both covers returned `COVERED` and `REVALIDATED`. An additional check of the exported waveform windows confirmed that every A request was a 4-byte Get, each address advanced by 4 bytes, the D and R handshake counts matched ARLEN+1, and every R beat had the original RID with RLAST asserted only on the final beat. Both traces start at address `0xfffff7fc`.

Both assertions were `BOUNDED_INCOMPLETE` at seven global frames. The R assertion returned the same status at ten frames. The ten-frame Get assertion timed out after 35 seconds. Both PDR runs were `INCONCLUSIVE`. The monitor counts D responses without correlating individual D payloads to the order of R beats. Arbitrary response order within a burst, FIXED and WRAP addressing, narrow or unaligned accesses, concurrent transactions and eventual completion remain open.

The [run directory](../results/runs/axi2tlul-live-eventmask-20261129/read-burst/) contains the exact proof inputs, run logs, native waveforms, checked windows and replay results.

## Aligned INCR write bursts and strobe forwarding

The [write-burst manifest](../axi2tlul-write-burst.q3a) enables a monitor for an isolated aligned full-width INCR burst of up to four beats. It records AW independently of W, captures W data and strobes by beat, and compares each accepted Put against the address and payload of the expected beat. The B assertion checks that BVALID follows the accepted AW, all W and A beats, and all D responses. It also checks BID and disallows a second B handshake for the observed burst.

All three covers returned `COVERED` and `REVALIDATED` from their saved inputs. Separate review of the waveforms confirmed the four Put handshakes at steps 7 through 10, the final D handshake at step 11, and exactly one B handshake for the burst at step 12. One trace accepted W at step 5 and AW at step 6. The mixed-strobe trace forwarded masks `0xf`, `0x5`, `0x0`, and `0x5`, with PutFullData only for `0xf`. In all traces the original WDATA and BID matched, the address advanced by four bytes per beat, and WLAST appeared only on the last W beat.

The nine-frame B assertion search returned `BOUNDED_INCOMPLETE`. The nine-frame Put assertion search timed out after 30 seconds. Both PDR runs returned `INCONCLUSIVE`. This evidence covers full-width aligned INCR only and shows completion in the selected traces. The next section records early and missing WLAST. Narrow lane masks, longer bursts, explicit per-tag D retirement, and multiple outstanding AW transactions remain open.

The [run directory](../results/runs/axi2tlul-live-eventmask-20261129/write-burst/) contains the exact inputs, native waveforms, checked windows, replay results, and assertion logs.

## WLAST mismatch and AWLEN termination

The write monitor compares WLAST with the expected final position from AWLEN. At BVALID, a new assertion compares the number of sampled write-error event pulses with the number of captured mismatches. The event can occur before an external A handshake if that channel stalls. The checker therefore counts events through BVALID without assuming the output event is triggered by the external handshake.

| WLAST in W beat order | Write-error pulse | Put handshakes | D handshakes | B handshake |
|---|---|---|---|---|
| Early, `1 0 0 1` | Step 7 | Steps 7–10 | Steps 8–11 | Step 12 |
| Missing, `0 0 0 0` | Step 10 | Steps 7–10 | Steps 8–11 | Step 12 |

Both covers were `COVERED` and `REVALIDATED`. Separate waveform checks confirmed a single error pulse, exactly four W/A/D handshakes with AWLEN = 3, and BVALID after the final D handshake in both cases. The event-count assertion returned `BOUNDED_INCOMPLETE` at seven global frames, timed out at ten frames, and returned `INCONCLUSIVE` in PDR. The covers use one isolated full-width INCR burst. Following-burst AW/W association, simultaneous early and missing WLAST, and proof of event timing for all stalls remain open.

The [WLAST run](../results/runs/axi2tlul-live-eventmask-20261129/write-last/) retains the input snapshot, waveform windows, native traces, replay results and assertion logs.

## TileLink device error mapping

The read checker records each accepted Get tag and associates D data and error status with its original beat. For a clean beat it checks unchanged RDATA and OKAY. For an error beat it checks zero RDATA and SLVERR. The write checker accumulates d_error through the accepted D responses and expects SLVERR when BVALID is asserted.

The read covers injected one error with nonzero D data at beat 1, 2 or 4 of a four-beat burst. The write cover injected one error on the first Put and had three clean D handshakes after it. All four covers returned `COVERED` and `REVALIDATED`. The waveform audit tracked request tags through reuse and confirmed that only the errored read beat returned zero data and SLVERR. It also confirmed clean data and status on the other R beats, RLAST on beat 4, and one SLVERR B handshake after all four write responses.

Both assertions returned `BOUNDED_INCOMPLETE` over eight global frames and `INCONCLUSIVE` in PDR. The read monitor covers up to four isolated, aligned full-width INCR beats. The write cover targets an error on the first beat only. Errors on middle and last write beats and general transaction concurrency remain open.

The [device error run](../results/runs/axi2tlul-live-eventmask-20261129/device-errors/) contains the exact input snapshot, native waveforms, audited windows and formal results.

## Wrong TileLink response opcode

The [fault manifest](../axi2tlul-bad-opcode.q3a) permits one mismatched D opcode per reset epoch on a live tag. Other responses keep the correct opcode constraint. The event assertions check next-sample assertion and deassertion of the bad-response signal. The existing read and write response monitors treat an opcode mismatch as an error alongside d_error.

| Case | Wrong D response | AXI and status | Separate reuse waveform |
|---|---|---|---|
| Read | AccessAck on Get tag 0, step 8 | Step 9 returns one R beat with zero data, SLVERR and RLAST. Bad response is high and orphan is low. | Tag 0 can be accepted again at step 10. |
| Write | AccessAckData on Put tag 4, step 8 | Step 9 returns one SLVERR B. Bad response is high and orphan is low. | Tag 4 can be accepted again at step 10. |

All four covers returned `COVERED` and `REVALIDATED`. The completion waveforms use d_error = 0 to isolate opcode mismatch. The assertion that the bad-response event clears after a sample without a wrong-opcode handshake was `PROVEN` and `PROOF_REVALIDATED` on the final monitor snapshot. The independent DRAT checker accepted initiation, consecution and safety. The next-sample event assertion timed out in PDR and both AXI error-mapping assertions were inconclusive. All three returned `BOUNDED_INCOMPLETE` at seven frames. General multi-slot recovery and prevention of double retirement remain open.

The [wrong-opcode run](../results/runs/axi2tlul-live-eventmask-20261129/bad-opcode/) includes native waveforms, audited windows, exact input snapshots, and the checked [PDR certificate](../results/runs/axi2tlul-live-eventmask-20261129/bad-opcode/tag-reuse/bad-event-clears-proof/).

## Illegal AXI read bursts

The [illegal-read manifest](../axi2tlul-illegal-read.q3a) classifies one isolated accepted AR from its address, size, length and burst type. Assertions check that the bridge never asserts TileLink AVALID, that each AXI R beat has the original RID, SLVERR and zero data, and that RLAST occurs only on beat ARLEN+1. A separate assertion checks one read-error event by completion.

| Isolated rejection cause | R beats in the replay |
|---|---:|
| Reserved ARBURST | 2 |
| ARSIZE above bus width | 2 |
| WRAP length outside 2, 4, 8 or 16 | 3 |
| Unaligned WRAP start | 2 |
| FIXED length greater than 16 | 17 |
| INCR crossing the 4 KiB boundary | 2 |

All six covers returned `COVERED` and `REVALIDATED` from the saved input snapshot. An additional waveform audit independently recomputed each rejection cause and confirmed it was the only cause in that trace. The audit also confirmed no TileLink AVALID from AR through completion, exactly one read-error pulse, and every expected AXI R result. The 17-beat FIXED case reached its cover at global step 26.

The three assertions returned `BOUNDED_INCOMPLETE` over eight global frames and `INCONCLUSIVE` in PDR. These results cover an isolated illegal read on the 32-bit configuration. The next section records illegal writes. Overlapping causes, interaction with unrelated traffic, and unbounded assertion proof remain open.

The [illegal-read run](../results/runs/axi2tlul-live-eventmask-20261129/illegal-read/) contains the native waveforms, audited windows, formal results and exact input snapshot.

## Illegal AXI write bursts

The [illegal-write manifest](../axi2tlul-illegal-write.q3a) classifies an accepted AW and counts W independently of AW, including data accepted beforehand. Assertions check that TileLink AVALID stays low, that exactly one B with the original BID and SLVERR follows the full W count, and that a burst with correct WLAST generates one illegal-AW event.

| Isolated rejection cause | W beats before B |
|---|---:|
| Reserved AWBURST | 2 |
| AWSIZE above bus width | 2 |
| WRAP length outside 2, 4, 8 or 16 | 3 |
| Unaligned WRAP start | 2 |
| INCR crossing the 4 KiB boundary | 2 |

All five covers in the table returned `COVERED` and `REVALIDATED`. The waveform audit recomputed the rejection cause and verified that it was the only one present. All five showed no TileLink AVALID, one write-error pulse, WLAST only on the last W beat, and the sole B handshake at step 9 with SLVERR and the original BID.

The 17-beat FIXED cover timed out at 26 and 21 transitions in the symbolic environment. A [directed manifest](../axi2tlul-illegal-fixed-write.q3a) removes unrelated traffic and external backpressure for this cover. Its searches at 22 and 20 transitions also timed out. The three assertions were `BOUNDED_INCOMPLETE` at eight global frames and `INCONCLUSIVE` in PDR.

The [illegal-write run](../results/runs/axi2tlul-live-eventmask-20261129/illegal-write/) retains the exact input snapshots, native waveforms, audited windows, and result logs. The later general-burst section supplies a native FIXED-length-17 replay and unbounded local rejection proofs. Full-bridge symbolic closure for FIXED length 17 and overlapping causes remains open.

## Read address, size and lane geometry

The [geometry manifest](../axi2tlul-read-geometry.q3a) enables an independent reference for legal FIXED, INCR and WRAP reads. It derives each transfer's aligned Get address and checks the byte mask against the span from the unaligned or aligned byte address to the end of that transfer. FIXED repeats the original byte address, INCR advances from the aligned base, and WRAP advances within the power-of-two burst region.

| Replayed case | Get address and mask behavior |
|---|---|
| FIXED, unaligned two-byte transfer, 4 beats | All Gets use address `0xfffffffe`, mask `0x8`. |
| INCR, unaligned two-byte transfer, 4 beats | First Get uses address `0xfffff7fe`, mask `0x8`. Following Gets advance by two bytes with masks `0x3`, `0xc`, `0x3`. |
| WRAP, aligned two-byte transfer, 4 beats | Starts at `0xfffffffe` and wraps to `0xfffffff8`. |
| WRAP, aligned two-byte transfer, 8 beats | Starts at `0xfffffffe` and wraps to `0xfffffff0`. |

All four covers returned `COVERED` and `REVALIDATED` from the source snapshot. An independent waveform audit recomputed every Get address, size and mask, including the wrap points. The eight-beat cover hit the memory limit with 18 transitions and completed with 14 transitions and a 3072 MiB command limit. The geometry assertion returned `BOUNDED_INCOMPLETE` at six global frames, timed out at eight frames, and was `INCONCLUSIVE` in PDR. The 32-bit run leaves write geometry, additional WRAP lengths and unbounded proof open.

The [geometry run](../results/runs/axi2tlul-live-eventmask-20261129/read-geometry/) contains the exact input snapshot, native traces, audited waveform windows and result logs.

## Write address, size and lane geometry

The [write-geometry manifest](../axi2tlul-write-geometry.q3a) extends the beat-indexed W scoreboard to verify legal FIXED, INCR and WRAP writes of up to four beats. It checks the aligned Put address, size, unchanged WDATA, and WSTRB clipped to the valid byte lanes. It expects PutFullData only when the resulting mask covers the entire aligned transfer region.

| Four-beat replay | Put addresses and masks |
|---|---|
| Unaligned FIXED, 2 bytes per transfer | Repeats address `0xfffffffe` and mask `0x8`. All four requests are PutPartialData. |
| Unaligned INCR, 2 bytes per transfer | Begins at `0xfffff7fe` with mask `0x8` and PutPartialData. It then steps by two bytes with masks `0x3`, `0xc`, `0x3` and PutFullData. |
| Aligned WRAP, 2 bytes per transfer | Starts at `0xfffffffe` and wraps to `0xfffffff8`. All four requests cover their complete aligned two-byte regions. |

All three covers returned `COVERED` and `REVALIDATED`. An independent waveform audit recomputed each address and mask from AW and W and checked unchanged WDATA and the opcode. In these traces WSTRB was `0xf`, which verifies clipping of bytes outside each narrow region. This earlier geometry run used arbitrary strobes in the monitor. The later attribute and write-strobe section adds dedicated narrow sparse and zero covers. Longer burst geometry remains open. The assertion returned `BOUNDED_INCOMPLETE` at five global frames, timed out at seven frames, and was `INCONCLUSIVE` in PDR.

The [write-geometry run](../results/runs/axi2tlul-live-eventmask-20261129/write-geometry/checked/) contains audited windows, native traces, saved inputs and assertion logs.

## Arbiter policy across five configurations

The [arbiter manifest](../axi2tlul-arbiter.q3a) instantiates the unmodified arbiter with a verification wrapper. The reference advances its own A-valid state, last-grant direction and preferred-tie count from expected grants. Request inputs, request payloads and backpressure remain symbolic. The comparison checks both grants and AVALID. The scope is the arbiter interface, where request-valid inputs already express eligibility from the read and write engines.

| Configuration | Observed tie grants at policy boundary |
|---|---|
| Round-robin (0, 0) | Read, write, read, write |
| Read priority (1, 0) | Read |
| Write priority (2, 0) | Write |
| Read priority with limit 3 (1, 3) | Read, read, read, write |
| Write priority with limit 2 (2, 2) | Write, write, read |

All 20 covers were replayed from archived per-mode manifests. These include read-only, write-only, first grant after reset with both requests, and each policy boundary. Separate waveform checks verified the grant order shown above. Bounded checking returned `BOUNDED_COMPLETE` across all five configurations at 13 global frames. At 65 global frames, the fixed-priority cases returned `BOUNDED_COMPLETE`; the other searches timed out. The original build returned `INCONCLUSIVE` in PDR. The investigation found that PDR omitted explicit frame-zero constraints when keeping only signals relevant to the assertion. The rebuilt executable preserves those constraints and passes the focused baseline and asynchronous-reset regressions. The cone-only fix still returned `INCONCLUSIVE` because the set of initial states did not carry the frame-zero input condition into later PDR queries. The next build adds a proof-only bit that identifies frame zero and restricts the reset input in that state. The [two-register reproducer](../results/runs/axi2tlul-live-eventmask-20261129/arbiter/initial-cone-repro/) and all five arbiter properties now return `PROVEN`. Each certificate was regenerated from source and all three DRAT obligations were accepted by the independent checker. The reset regression also observed and replayed a genuine assertion failure at frame zero, and a previously emitted certificate reopened successfully on the new build.

The proofs cover grants and AVALID for the isolated arbiter over all modeled request and backpressure traces under the startup reset contract. The arbiter inputs describe requests that are already eligible. Proof of how the integrated bridge computes those inputs and proof for parameter limits other than the five tested configurations remain open. PDR reruns for integrated tag encoding, tag uniqueness, and WLAST event counts reached the 25-second search limit with the new build. Their [run logs](../results/runs/axi2tlul-live-eventmask-20261129/pdr-startup-rechecks/) preserve the remaining proof limits.

The [arbiter run](../results/runs/axi2tlul-live-eventmask-20261129/arbiter/) contains all input snapshots, waveform windows, replay and solver results.

## Integrated arbitration eligibility and ID contexts

The [integrated eligibility manifest](../axi2tlul-integrated-eligibility.q3a) uses the complete bridge with four read and four write slots, two ID contexts per direction, and 2-bit AXI IDs. The extra ID bit makes a third distinct ID reachable. The monitor reads the existing context-valid bits, IDs and slot-busy state. It recounts free slots independently of the design's counters, checks the context match or availability and slot budget against both allocation-ready outputs, and checks that grants go only to eligible directions and are mutually exclusive. It also checks uniqueness of the two live IDs per direction.

All three covers returned `COVERED` and `REVALIDATED`. An independent waveform audit confirmed both contexts were occupied by different IDs at step 10 when ID 2 waited despite free slots and that the same head request was granted at step 11 after a context became free. This happened separately on the read and write paths. The third waveform reached a simultaneous eligible read/write request with one read grant under round-robin mode.

The [integration run](../results/runs/axi2tlul-live-eventmask-20261129/integrated-eligibility/production-observer/) contains exact inputs, native waveforms, independently checked windows and solver logs. The cover results apply to the two-context, 2-bit ID configuration. All five assertions comparing allocation against the independent context/slot model or checking context uniqueness returned `BOUNDED_INCOMPLETE` at nine global frames and timed out after 22 seconds in PDR.

A separate composition assertion proves that in the full bridge a grant is exclusive and requires that direction's request-valid, allocation-ready, and allocation-enable all to be high. This assertion is `PROVEN` for the same five modes and limits covered by the standalone arbiter proof. All five certificates were regenerated from source and all 15 DRAT obligations passed the independent checker. This proves the grant connection to the RTL eligibility signals. The independent correctness and lifecycle checks of those signals remain open. [Grant composition certificates](../results/runs/axi2tlul-live-eventmask-20261129/integrated-eligibility/grant-composition/).

## Slot tables and the read allocation demand contract

The [read](../axi2tlul-rd-rob.q3a) and [write](../axi2tlul-wr-rob.q3a) manifests instantiate the original reorder buffers independently with four slots, two contexts and 2-bit AXI IDs. All ports remain symbolic. Both ID uniqueness assertions were `PROVEN` after startup reset under arbitrary port input histories. Both proofs revalidated from source and passed all six independent DRAT obligations. Covers for two live contexts and four occupied slots replayed for both tables.

The unconstrained read table produced three replayed failures for the free count, allocation eligibility and busy-slot reuse assertions. The free-count witness shows all four slots busy and the free count equal to 0 at step 8. The environment then requests an allocation with i_alloc_need = 0, which the table accepts. By step 9 the counter has wrapped to 7 while the bitmap still shows no free slot. The full bridge's read request engine was independently proved to supply 1 through 4 on that wire, with a source-revalidated certificate and all three DRAT obligations accepted. The zero-demand witness therefore identifies an out-of-contract standalone input for this bridge configuration.

The [read contract manifest](../axi2tlul-rd-rob-contract.q3a) encodes the independently proved demand range. It still reaches and replays all four read slots occupied. With this contract the three read capacity assertions returned `BOUNDED_COMPLETE` in seven global frames and reached the PDR query limit. On the unconstrained write table, allocation eligibility and no busy-slot allocation returned `BOUNDED_COMPLETE` in ten frames. The free-count assertion returned `BOUNDED_COMPLETE` in seven frames and timed out in ten. Its longer PDR attempt also reached the query limit. Unbounded free-count and allocation proofs remain open.

The [slot-table run](../results/runs/axi2tlul-live-eventmask-20261129/rob-invariants/) retains the exact source snapshots, three checked certificates, native cover traces, and the audited zero-demand counterexamples.

## Slot-table transition lemmas

The read and write reorder-buffer wrappers now separate three facts used in the free-count proof. PDR proved all three for each table. The six certificates were regenerated from source and the independent DRAT checker accepted all 18 obligations.

| Lemma | Statement |
|---|---|
| Reset | A sampled asserted reset leaves an empty bitmap and restores the counter to the configured slot count by the next sample. |
| Free-slot selection | If the bitmap has an unused slot, the allocation index selects an unused entry. |
| Count preservation | If the current counter agrees with the bitmap and any retirement targets a busy slot, the next counter agrees with the next bitmap. |

The read proof uses the separately proved demand range 1 through 4. The write proof leaves its inputs symbolic. A simultaneous allocate/retire cover was replayed on each table. At read step 7 and write step 2, slot 0 retired and slot 1 was allocated, the bitmap changed from `0x1` to `0x2`, and the independent free count remained 3.

PDR reached its query limit on `pending implies busy` and `retirement selects a busy slot` for both tables. The four bounded searches returned `BOUNDED_COMPLETE` at eight global frames. The retirement hypothesis of the count-preservation lemma therefore remains an open unbounded obligation.

The [transition-lemma run](../results/runs/axi2tlul-live-eventmask-20261129/rob-transition-lemmas/) includes the proof certificates, exact inputs, native waveforms and audited transition windows.

## Retirement source and live queue partition

For each original reorder buffer, the retirement-source assertion proves that whenever a slot retires, its index is the head of a valid nonempty context. PDR returned `PROVEN` on both read and write tables. Both proofs revalidated from source and all six independent DRAT obligations passed. The read table uses the separately proved nonzero allocation-demand contract.

The queue partition monitor follows each live context from its head to its tail. It checks that the walk visits only busy slots, reaches the tail without a cycle, shares no slot with another live context, covers exactly the busy bitmap, and leaves no pending bit on a free slot. The nontrivial cover on each side replayed two live queues at step 8. The waveform audit followed the actual successor entry for queue 0 and confirmed queues `[0, 1]` and `[2]` partitioned the bitmap.

The queue partition assertion was `BOUNDED_COMPLETE` at six global frames on both tables. Both PDR searches reached their limit, and the longer nine-frame read search timed out. This earlier run left the induction obligation unresolved. The subsequent checked induction results below establish the queue partition and prove that the selected retirement target is busy.

The [queue run](../results/runs/axi2tlul-live-eventmask-20261129/rob-queue-partition/) holds exact inputs, certificates, checked linked-queue waveform windows and search logs.

## Queue partition reset and preservation

Two verification views follow queue links before and after the RTL update. The next view reads the original context and bitmap next-state expressions and applies the RTL link write enable, index and data to the old successor vector. Separate assertions check the reset base, preservation of the partition, and that the next view matches what is actually sampled on the following clock. A follow-up expands the commit comparison to include the free counter.

| Verified lemma | Read and write result |
|---|---|
| A sampled reset establishes an empty, valid partition | Both `PROVEN` |
| A valid partition is preserved if the current count matches the bitmap and live context IDs are distinct | Both `PROVEN` |
| The queue view, bitmap and free counter commit as predicted | Both `PROVEN` |

All six results in the table revalidated from source, and all 18 DRAT obligations passed the independent checker. The read table uses the previously proved nonzero allocation-demand contract. The read waveform at step 7 appended slot 2 after slot 0 while retiring slot 1. The write waveform at step 7 appended slot 2 after slot 1 while retiring slot 0. Both replayed and the audited pre/post queue masks partitioned the corresponding bitmaps.

Direct PDR of the combined capacity invariant still reached its query limit on both tables. This historical run established the reset base and conditional steps. The subsequent checked induction results below establish the combined invariant and pending-on-busy condition under the explicit initial-reset contracts. The [lemma run](../results/runs/axi2tlul-live-eventmask-20261129/rob-queue-induction/) and [expanded commit run](../results/runs/axi2tlul-live-eventmask-20261129/rob-queue-joint/) preserve the certificates, source snapshots and waveform windows.

## Checked induction for slot capacity and reset readiness

The final Windows development build independently certified the combined capacity invariant for the original read and write reorder buffers. Each configuration uses four slots, two contexts, and a two-bit ID. The read result is conditional on the independently proved bridge demand range of one to four slots. Both manifests explicitly assert reset at the initial frame. The remaining input choices are symbolic within each manifest.

| Assertion | Checked result |
|---|---|
| Combined capacity, queue partition, free counter, allocation eligibility, no busy-slot allocation, and busy retirement target | All six proved on both ROBs |
| A pending slot is busy | Proved on both ROBs using pending/done mutual exclusion inside the candidate invariant |
| Sampled DREADY follows the reset-release schedule | Proved on the live 32-bit bridge with symbolic RREADY and BREADY |

All 15 claims revalidated by regenerating the model from the frozen inputs. The standalone DRAT checker accepted all 45 proof obligations. The candidates are checked from source through initialization, preservation, and the target assertion. The pending check permits stale done bits on free entries and requires pending bits to belong to busy entries. Standalone ROB proofs cover their recorded parameter values and do not by themselves establish end-to-end AXI transaction accounting.

The independent DREADY reference tracks only reset and clock events. After a reset sample at frame 0, the cover replay shows reset released with DREADY low at frame 1 and DREADY high at frame 2. The frame-zero pre-transition DREADY value is unconstrained by the model. The checked schedule-equivalence assertion applies at clock samples outside reset. That early candidate did not constrain the temporal monitor state. The later [D-channel readiness and reset-epoch proof](#d-channel-readiness-and-reset-epochs) supplies separate temporal certificates.

[ROB and DREADY certificates](../results/runs/axi2tlul-live-eventmask-20261129/rob-source-invariant-final/) · [Pending and queue certificates](../results/runs/axi2tlul-live-eventmask-20261129/rob-pending-invariant/) · [Reset waveform window](../results/runs/axi2tlul-live-eventmask-20261129/protocol-reset/c_reset_release.waveform.json) · [Reset cover and Make replay](../results/runs/axi2tlul-live-eventmask-20261129/make-reset-release/)

**Việt.** Đã chứng minh trực tiếp bất biến dung lượng, phân hoạch hàng đợi, bộ đếm slot trống, điều kiện cấp phát, cấp phát vào slot trống, slot retire đang bận và quan hệ pending/busy ở cả ROB đọc lẫn ghi. Proof đọc dùng điều kiện nhu cầu cấp phát 1–4 đã được chứng minh riêng. DREADY khớp lịch reset tại các mẫu ngoài reset, với RREADY và BREADY để tự do. Cả 15 kết quả đã dựng lại từ nguồn, và trình kiểm tra DRAT độc lập chấp nhận 45 nghĩa vụ.

## Read-burst locking, reservation, and channel stability

**Configuration.** The bridge runs use CFG-FORMAL (32-bit data and addresses, four slots and two contexts per direction, one-bit AXI ID, round-robin arbitration). The standalone read ROB lock and slot-owner checks were each certified for one-bit and two-bit AXI IDs. All manifests use explicit initial reset.

- **Read-burst lock.** An interface monitor locks RID from the first accepted nonfinal R beat through the RLAST handshake. The invariant reconciles this monitor with the two buffered stages and the ROB's scheduling lock. The standalone proof also establishes that every queued slot carries its owning context's ID. The independently proved read-demand range is 1–4 on the one-bit bridge configuration. The production top connects RVALID, RREADY, RID and RLAST directly to the read ROB, so the block result applies to the integrated cross-ID lock under that demand contract. The full-bridge automatic PDR search reached its query cap. The later same-ID composition section adds FIFO retirement and response identity certificates.
- **Read reservation and pinning.** At the presented first request of a legal read burst, the bridge requires allocator acceptance with an independently checked demand of `min(ARLEN+1, PARA_NUM_RD)`. The standalone allocator proof connects acceptance and demand to sufficient free bitmap slots and an eligible context. The bridge proof requires an allocated context for the pinned ID throughout an active legal burst. The standalone proof preserves the allocated context across cycles with a matching pin, including retirement of the last queued slot.
- **Stalled outputs.** At the full bridge, each of AXI R, AXI B and TileLink A retains VALID and every payload field across a sampled stall. The reference records the stalled payload and clears the obligation on asynchronous reset. The proofs use the three AXI Manager hold assumptions and symbolic READY. Separate AW and W acceptance covers were replayed. The TileLink A waveform confirms stall at global step 5, acceptance at step 6 and unchanged payload.

The competing-burst cover replayed with ID 0 contributing a two-beat INCR burst and ID 1 a single-beat request. The genuine TileLink request tags and distinct data tokens were checked in the extracted waveform. The original scenario-wide assertions for expected Gets and exact tagged response sequence timed out at the 17-transition bound. The cover establishes the concrete ordering below.

| Global step | Observed event |
|---:|---|
| 10 | TileLink completes the first beat of ID 0 |
| 11 | AXI accepts ID 0 with RLAST low |
| 12 | TileLink completes the competing ID 1 beat |
| 14 | TileLink completes the tail of ID 0 |
| 15 | AXI stalls on ID 0 with RLAST high |
| 16 | AXI accepts the ID 0 tail |
| 17 | AXI accepts ID 1 with RLAST high |

All **12 new proof claims** revalidated from their frozen source, and the independent DRAT checker accepted all **36 obligations**. The four new witness runs replayed with closed assumptions. The original RTL hashes match the synchronized inputs.

**Việt.** ROB đọc đã chứng minh giữ RID đến hết RLAST với hai độ rộng ID. Bridge đã chứng minh điều kiện dự trữ slot cho beat đầu và có context cho ID đang pin. Cả AXI R, AXI B và TileLink A giữ VALID và toàn bộ payload khi stall. Waveform cho thấy TileLink trả ID 1 trước beat cuối ID 0, còn AXI hoàn tất ID 0 trước ID 1. Việc gắn từng beat với đúng burst khi nhiều giao dịch có cùng ID vẫn cần proof tổng quát.

[Read ordering, certificate and waveform audit](../results/runs/axi2tlul-live-eventmask-20261129/read-interleave/) · [Slot reservation and context pinning](../results/runs/axi2tlul-live-eventmask-20261129/read-reservation/) · [Channel hold proofs and handshake covers](../results/runs/axi2tlul-live-eventmask-20261129/protocol-holds/)

## AXI attributes and write strobes

**Scope.** The live 32-bit, round-robin bridge was checked with both 18-bit and 20-bit TileLink AUSER. The runs preserve the four-slot, two-context configuration. The wider variant exercises reserved AUSER bits [19:18]. Other data widths and parameter combinations remain outside these results.

- **Address attributes.** Two reference FIFOs track the instruction bit accepted on AXI AR and AW. At a read or write grant, the monitor selects the bit belonging to that burst and expects the complete AUSER word. The checked result proves `4'h6` for instruction and `4'h9` for data, default integrity `7'h7f` in both fields, and zeros in reserved bits. Four covers separately replayed both values on reads and writes.
- **Ignored attributes and exclusive accesses.** The frozen RTL source audit found that AxCACHE, AxQOS, AxREGION and AxLOCK each appear only in their input declaration. AxPROT has one consumer per direction and passes only bit 2 into the address skid. Two covers replayed simultaneous variation of CACHE, QOS and REGION across accepted addresses for each direction. A separate proof excluded EXOKAY and DECERR encodings on both AXI response channels. Clean single-beat exclusive read and write transactions each replayed with AxLOCK asserted and an OKAY response. The OKAY witnesses cover one transaction per direction.
- **Write strobes.** An independent reference FIFO retains accepted W payloads. The checker computes the lane mask from the current write beat's geometry, intersects it with WSTRB, and checks the granted request's registered TileLink opcode, mask, and unchanged WDATA. PutFullData requires coverage of the full aligned transfer region. The address and size calculations for general burst streams are separate obligations.

| Replayed write scenario | AXI WSTRB | Effective A mask | TileLink A opcode |
|---|---:|---:|---|
| Full bus, full | `0xf` | `0xf` | PutFullData |
| Full bus, partial contiguous | `0x3` | `0x3` | PutPartialData |
| Full bus, single lane | `0x4` | `0x4` | PutPartialData |
| Full bus, sparse | `0x5` | `0x5` | PutPartialData |
| Full bus, zero | `0x0` | `0x0` | PutPartialData |
| Narrow region, fully covered | `0xf` | `0x8` | PutFullData |
| Narrow region, sparse input | `0x5` | `0x4` | PutPartialData |
| Narrow region, zero | `0x0` | `0x0` | PutPartialData |

Five final proof claims revalidated from frozen source. The standalone DRAT checker accepted all 15 obligations. Sixteen covers replayed with closed assumptions and the saved waveform windows were audited. Every copied DUT source matched the synchronized RTL hashes.

**Việt.** Đã chứng minh ánh xạ ARPROT/AWPROT sang AUSER và đường WSTRB/WDATA từ bắt tay W đến TileLink A trên cấu hình 32 bit. Các bit integrity giữ giá trị mặc định, bit dành riêng bằng 0. RTL bỏ qua CACHE, QOS, REGION và LOCK theo kiểm tra kết nối. Hai dạng sóng exclusive đọc/ghi xác nhận OKAY khi thiết bị trả kết quả sạch. Dạng sóng WSTRB gồm truyền đủ bus và truyền hẹp, với mask đủ, thiếu, một lane, rời rạc và bằng 0.

[Attribute and mask certificates and waveform audit](../results/runs/axi2tlul-live-eventmask-20261129/attribute-mask-closure/) · [CFG-FORMAL and exclusive-access runs](../results/runs/axi2tlul-live-eventmask-20261129/attributes-cfg-formal/)

## Bridge reset, stale replies, and D-channel classification

The CFG-FORMAL reset monitor independently establishes the reset epoch at the asynchronous falling edge. A checked induction certificate establishes that the bridge's **25 interface outputs are zero**, skids and request engines are empty, the read and write ROBs have no busy, pending, done, or active context state, and both free counts are restored. The property checks the first functional sample after release. The induction predicate is preserved at modeled global steps after initialization, including reset assertion with no functional edge. Values at the initial pre-transition sample are arbitrary in this model. A second certificate rules out a new A request or AXI R/B completion before any AXI ingress in the new epoch, even with symbolic D traffic.

The mixed-direction waveform has a live read and write at step 12. Reset goes low at step 13 with no clock event. At step 14, reset is released, all ports are zero, both ROBs are empty, and each free count is four. Earlier stale-read and stale-write waveforms remain retained.

An independent exact-match reference classifies incoming D tags against every pending slot, including all source bits. D handshakes with no pending match pulse orphan on the next sample and cannot write read-data storage or complete a pending slot. A wrong opcode on a pending slot pulses bad response. This holds with symbolic channel-D inputs under the modeled reset behavior. Three-bit and four-bit tag variants were checked. In the four-bit waveform, source `0x8` is rejected although its low bits match live read slot 0. A stale reply identical to a newly reused **pending** tag cannot be distinguished from a valid current-epoch reply by this interface. The system reset contract still applies.

**REQ-RESET-001 wording discrepancy.** A separate replayed counterexample wrote `0xffffffff` to read-data array entry 0 at step 12. The word survived reset at step 13 and was still present at step 14 while the ports and transaction-control state passed the reset checks. The source array has no reset. This contradicts the literal interpretation that reset erases data storage. The waveform is saved separately with the exact sources and the original solver and replay logs.

Six proof claims revalidated from source and the independent DRAT checker accepted all 18 obligations. Two covers and the literal storage counterexample replayed with closed assumptions. The reset and D-channel proofs above use two-state Event Mask semantics.

**SVA-012, four-state payload checks.** After extending four-state lowering to handle dynamically indexed writes to fixed unpacked arrays, the complete original RTL lowered. The three separate properties for AXI R, AXI B and TileLink A each returned `BOUNDED_PASS` through sample index 4 (five samples, including index 0). They check that VALID is known and that a valid payload has no X/Z after a modeled reset, with binary functional inputs. All three revalidated from source and passed the standalone DRAT checker. Read and write covers both replayed and exported VCD, with valid traffic at index 4. The combined query timed out at sample bounds 5 and 8. Longer sequences remain open.

[Bounded four-state certificates and VCDs](../results/runs/axi2tlul-live-eventmask-20261129/reset-four-state-split/) · [Longer four-state attempts](../results/runs/axi2tlul-live-eventmask-20261129/reset-four-state-proof/)

**Việt.** Đã chứng minh reset đưa 25 đầu ra về 0, xóa các giao dịch và khôi phục số slot trống ở cả hai ROB. Khi chưa có giao dịch AXI mới, bridge không phát yêu cầu hay phản hồi từ epoch trước. TileLink D dùng toàn bộ source tag để phân loại orphan và sai opcode. Phản ví dụ cho thấy RAM vẫn giữ dữ liệu sau reset, dù đầu ra và trạng thái giao dịch đã được xóa đúng.

[Reset and D-channel proofs and waveforms](../results/runs/axi2tlul-live-eventmask-20261129/reset-d-response-closure/) · [RESET-SPEC-001 counterexample](../results/bugs/RESET-SPEC-001-storage-retention/) · [Four-state frontend probe](../results/runs/axi2tlul-live-eventmask-20261129/reset-four-state-probe/)

## Bounded first-beat latency, throughput, and read reservation

The 32-bit CFG-FORMAL performance scenarios start after reset. Only one direction issues AXI traffic per scenario, the receiver READY inputs remain high, and the TileLink device returns each accepted tag in the next cycle with no error. Two AXI bursts of two beats each use the same ID. The reference checks timing from observed AXI handshakes, with manager inputs held until accepted. Neither DUT READY nor DUT output validity is assumed.

| Checked signal path | Result |
|---|---|
| AR → TileLink Get | First AR handshakes at cycle 2 and the first Get at cycle 3. Both bursts issue in cycles 3–6 without a bubble. |
| AW + first W → TileLink Put | First AW and W handshake at cycle 2 and the first Put at cycle 3. Both bursts issue in cycles 3–6 without a bubble. |
| TileLink D → AXI R | D handshakes in cycles 4–7 and R in cycles 5–8. Each RDATA token matches its source beat. RLAST asserts only at cycles 6 and 8. |
| Last write D → AXI B | Last-beat D handshakes at cycles 5 and 7, followed by OKAY B at cycles 6 and 8. |

The eight event assertions completed a 10-global-transition search without a failure. Standalone certificates and witness checks are recorded separately below. Six four-state assertions for input readiness, consecutive A requests, and D readiness passed through sample index 8 (nine samples). Each direction revalidated from source and passed the independent DRAT checker. Both four-state completion covers were replayed and exported to VCD. The event-profile read and write traces were audited using functional clock sample numbers.

**Read slot reservation (ASM-017).** Two four-beat reads use the same contract. AR for the second burst is accepted at cycle 3. At cycles 6 and 7, the next burst needs four slots and only two and three are free, respectively. The final Get of the first burst is at cycle 6. The next burst first Gets at cycle 9 after the reservation becomes available at cycle 8. A separate unbounded certificate proves that an insufficient free-slot count prevents the read grant. This evidence distinguishes the observed two idle A cycles from the fully eligible two-beat cases. ASM-017 remains marked open in the specification.

**Stored read pipeline.** A four-beat read receives D in reverse tag order, so beats 1–3 are already stored when the first beat completes at cycle 10. R outputs appear at cycles 11, 13, 14, and 15. Storage fetches occur consecutively at cycles 11–13. The replay audit independently verifies read data order and the two-cycle first stored-beat delay from its first eligible head sample. An unbounded local certificate proves that each real storage fetch enters the prefetch stage and presents the saved payload at the next R sample once the R register can accept it, with arbitrary R backpressure. The end-to-end symbolic prefetch timing check reached its wall-time limit.

The four-state query that combined AXI response timing and all payload fields exceeded the DRAT checker clause limit at sample 8. Two separate AXI VALID schedule certificates passed through sample 8 and the independent DRAT checker accepted both. Combined response timing plus payload remains covered by the finite event checks and the waveform audit. General latency across arbitrary traffic and write address/data skew remains open. The evidence is for the stated finite scenarios and local transition properties.

**Việt.** Với hai burst hai beat, một hướng chạy riêng và thiết bị trả D ở chu kỳ kế tiếp, TileLink nhận liên tiếp bốn yêu cầu. Độ trễ bypass và B response là một chu kỳ kể từ D tương ứng. Burst đọc bốn beat kế tiếp chờ đủ bốn slot và tạo hai chu kỳ trống trên kênh A. Ca trả D đảo thứ tự xác nhận ba beat lấy từ bộ đệm xuất hiện liên tiếp sau độ trễ đầu prefetch. RTL và đặc tả khớp mã băm đầu vào.

[Two-beat timing and waveform audits](../results/runs/axi2tlul-live-eventmask-20261129/performance-stream/) · [Certified request timing](../results/runs/axi2tlul-live-eventmask-20261129/performance-stream-four-state/) · [Certified AXI VALID timing](../results/runs/axi2tlul-live-eventmask-20261129/performance-axi-response-timing/) · [Reservation and prefetch waveforms](../results/runs/axi2tlul-live-eventmask-20261129/performance-read-pipeline/) · [Local storage-pipeline certificate](../results/runs/axi2tlul-live-eventmask-20261129/performance-store-pipeline/)

## Same-ID ordering, retained completions, and bridge composition

The same-ID proof uses a slot-age relation derived from accepted allocations and retirements. Each entry records which still-live slots of that ID arrived earlier. It is compared with positions in the actual linked context queues. The certificates cover the two four-slot ROBs with two contexts and AXI ID widths of one and two bits. The read ROB uses the independently proved demand range of 1–4. Proofs begin with explicit asynchronous reset and allow symbolic completion order and AXI backpressure in the selected manifests.

| Proof obligation | Checked behavior |
|---|---|
| Queue membership and age ordering | Each live queue slot matches the independently captured allocation ID and LAST flag. The linked queue agrees with the order of all live same-ID allocations. |
| FIFO retirement | A slot retires only after all earlier live slots of the same ID retire. |
| Response identity | Read RID and RLAST follow the retired slot through bypass or prefetch. A write BID/BVALID follows the last retired slot of its burst. |
| Read payload retention | A completed live read retains its data in the original array storage. Prefetch and bypass return the expected word or zero for an error. RRESP follows the completion status. |
| Write status retention | Each live completion retains its error flag until retirement. The independently accumulated same-context error is carried into B and cleared for the next burst. |
| Bridge composition | The ROB allocation ID matches the accepted AR/AW metadata. Each real allocation appears on TileLink A with the matching direction and source tag, with no overwrite of a stalled A request. A legal write burst keeps its context while its ID is pinned. |

The read-data certificate includes the original two-port array storage and covers the 32-bit CFG-FORMAL memory implementation. The write-error certificate covers the one-bit ID configuration. The full-bridge checks use the legal-tag environment. Earlier read and write arbitration, hold, and reset certificates provide the supporting composition evidence.

The full-bridge witness in each direction accepts two bursts of the same ID with lengths two and one, then answers all three TileLink requests in reverse tag order. Both witnesses include an AXI stall.

| Direction | D order, global steps 10–12 | Replayed AXI response |
|---|---|---|
| Read | Tags 2, 1, 0 with distinct data tokens | At 14–16, original beat data order `0x46530001`, `0x46530002`, `0x46530003`. RLAST marks the second and third beats. |
| Write | Tags 6, 5, 4. Only tag 6, belonging to the second burst, has an error. | At 14 and 16, two BID=0 responses in order: OKAY then SLVERR. |

The request-set assertions completed at 12 global transitions. The full-bridge assertions comparing the entire response payload sequence reached their 14-transition wall-time limit. The eight saved waveform runs replayed with closed assumptions. The 18 unbounded claims revalidated from their frozen sources and the standalone DRAT checker accepted all 54 obligations. A fresh source hash audit matched all 10 DUT files and the specification.

**Việt.** Đã chứng minh hai ROB retire đúng thứ tự với cùng ID và giữ dữ liệu đọc hoặc lỗi ghi cho từng slot cho đến lượt trả. Proof tầng bridge xác nhận ID lấy từ AR/AW đã bắt tay, tag theo đúng slot đã cấp, và request đang stall không bị ghi đè. Waveform toàn bridge cho thấy TileLink trả ngược thứ tự nhưng AXI vẫn trả dữ liệu R đúng thứ tự và B lần lượt OKAY rồi SLVERR. Proof payload đầu-cuối cho toàn bộ cửa sổ 14 bước vẫn còn mở.

[Same-ID ROB certificates](../results/runs/axi2tlul-live-eventmask-20261129/rob-same-id-order-final/) · [Read-data and write-status certificates](../results/runs/axi2tlul-live-eventmask-20261129/rob-retained-responses/) · [Bridge ID and A-tag composition](../results/runs/axi2tlul-live-eventmask-20261129/order-bridge-composition/) · [Write context pinning](../results/runs/axi2tlul-live-eventmask-20261129/order-write-pin/) · [Audited whole-bridge waveforms](../results/runs/axi2tlul-live-eventmask-20261129/bridge-same-id-reverse/)

## General burst geometry, illegal lengths, and WLAST

A closed-form reference computes each beat's address from the accepted start address, burst type, size, length, and beat ordinal. It checks the aligned TileLink address, size, byte lanes, and the final-beat flag. The write reference also checks WSTRB clipping, Put opcode, and unchanged WDATA. For a legal burst and available resources, each eligible beat is offered, and only a real grant advances the burst. Each incoming address is taken once, and each real write grant consumes one W transfer.

**Proved configuration.** The native read and write request engines were checked unbounded with 32-bit addresses/data and with 40-bit addresses and 64-bit data. The local grant contract allows a grant only for a valid request. Allocation acceptance and stalls are symbolic. A separate CFG-FORMAL proof checks that AR/AW skids preserve the entire accepted address word and that the bridge's registered TileLink A fields match the granted beat. The independent 64-bit evidence applies to the request engines.

**Legality and rejected bursts.** The reference classifies reserved type, oversize, FIXED length above 16, malformed WRAP length/alignment, and INCR page crossing. Both request engines agree for symbolic addresses, sizes, and lengths. Both discard an illegal head with one initial error indication and no real request. The read engine counts each synthetic read beat through the original length. The write engine consumes the original number of W beats and allocates a synthetic write completion only on the last. Splitting count induction from the address calculation resolved the proof-artifact limit on both wide engines.

**WLAST.** Two copies of the real write request engine receive identical inputs with opposite WLAST values. The proof checks equality of readiness, request contents, allocation, and burst progression. A separate proved equation ties the error event to each consumed mismatch or illegal AW. The live directed replay also pairs both beats of the first AW correctly after early WLAST and missing tail WLAST, then transfers the following AW's distinct WDATA to the correct address. AXI reports two write-error pulses and two clean OKAY responses in that replay, with clean TileLink responses.

| Replayed evidence | Result |
|---|---|
| Seven geometry covers per direction | Unaligned FIXED; first beat of INCR length 256; exact 4 KiB end; WRAP lengths 2, 4, 8, and 16 each crossing their container boundary. |
| Maximum INCR directed replay, read and write | All 256 issued beats checked from `0x0c00` through `0x0ffc` with the final flag asserted once, on sample 256. |
| Illegal FIXED length 17, full bridge | AW at sample 2, all 17 W handshakes at samples 2–18, one error pulse at sample 3, one SLVERR B at sample 21, and zero TileLink A requests. |
| Early and missing WLAST, followed by a clean write | The first burst sends WDATA 5 and 7 at addresses `0x100` and `0x104`. The following burst sends WDATA 9 at `0x200`. BID order is 0 then 1. |

All 24 unbounded claims revalidated from source and the standalone DRAT checker accepted 72 obligations. Twenty solver-generated covers replayed with closed assumptions. Four additional concrete stimuli were replayed through the native four-state evaluator and audited from their VCDs. The 260-frame symbolic maximum-INCR covers and the full-bridge symbolic FIXED-length-17 checks reached wall-time limits. General transaction completion accounting across simultaneous traffic and error scenarios remains open. The original ten RTL files and live specification match their synchronized hashes.

**Việt.** Đã chứng minh cách tính địa chỉ, kích thước và mask cho mọi beat được cấp quyền ở hai bộ tạo yêu cầu. Cấu hình 32 bit còn có proof giữ nguyên thông tin AR/AW và chuyển đúng hình học beat sang TileLink A. Ca INCR 256 beat đã đi đủ đến `0x0ffc`; ca FIXED 17 beat nhận đủ W rồi trả SLVERR mà không phát A. WLAST sai chỉ báo lỗi, và waveform đã xác nhận dữ liệu của burst kế tiếp vẫn được ghép đúng.

[Geometry and bridge transport certificates](../results/runs/axi2tlul-live-eventmask-20261129/request-geometry-final/) · [Legality and wide-count proofs](../results/runs/axi2tlul-live-eventmask-20261129/request-geometry-legality/) · [Wide count certificates](../results/runs/axi2tlul-live-eventmask-20261129/request-geometry-wide-counts-final/) · [WLAST certificates](../results/runs/axi2tlul-live-eventmask-20261129/request-wlast-independence/) · [Directed VCDs and audits](../results/runs/axi2tlul-live-eventmask-20261129/burst-directed-source-replay/)

## Asynchronous reset on the updated Windows installation

The Windows development build was installed in place and its build identity and SHA-256 were checked after replacement. The focused suite exercised both separators with both process forms, active-low and active-high reset, explicit initial reset, a mixed combinational sensitivity list, and binary reset in the sampled four-state model. The Event Mask cover replay shows all four active-low variants returning to their reset values between consecutive clock samples. Its safety certificate passed all three independent DRAT checks. The four-state checks also replayed the between-sample reset cover and verified the five bounded assertion certificates.

The installed executable ran the archived live bridge manifest against the original ten RTL files. The A-channel VALID stability proof was regenerated from source and passed three independent DRAT checks. The reset-release cover replayed at global step 2 without an open input assumption. All ten working RTL hashes and the specification hash match the input synchronization record.

**Việt.** Đã cài bản Windows development và xác minh mã băm. Bốn tổ hợp `always`/`always_ff` với dấu phẩy/`or` đã qua kiểm tra reset giữa hai cạnh clock. Proof ổn định A VALID và cover nhả reset của bridge đã chạy lại trên bản đã cài.

[Build and bridge evidence](../results/runs/axi2tlul-live-eventmask-20261129/reset-sensitivity-separators/)

## Integrated tag lifetime and per-direction capacity

At CFG-FORMAL (four read slots, four write slots, two contexts per direction, one-bit AXI IDs, three-bit TileLink source tags), seven bridge assertions proved with the strengthened invariant. The invariant relates RTL pending slots to the disjoint union of the request reserved at A and requests already issued and awaiting D. It also requires a reserved tag to identify a valid slot in the correct direction. The two original reorder buffers separately proved the allocator contract (pending implies busy and a new allocation selects a free slot). The read-side contract uses the separately proved bridge read-demand range of one to four. The bridge proof uses these allocator facts as assumptions under the modeled legal TileLink device contract. All nine certificates revalidated from their archived source, and all 27 independent DRAT obligations passed.

| Bridge checks | Result |
|---|---|
| Pending equals reserved or issued, and A cannot reuse a live tag | `PROVEN` |
| D completes the matching issued tag and updates the RTL pending bitmap exactly | `PROVEN` |
| Original A encoding and outstanding uniqueness properties | `PROVEN` |
| Original read and write A throttling properties when their tag bank is full and no matching D completes | `PROVEN` |
| No orphan or bad-response event after a legal D response | This invariant alone was insufficient. See the checked extension below. |

Three replayed covers finished with no open assumption. Audited trace windows show write A tag 4 with read D tag 0 on the same sample, read A tag 0 with write D tag 4 on the same sample, and a stalled A request holding tag 0 until acceptance on the next clock sample. A D handshake clears pending for its matching request. Physical slot reuse is gated by ROB busy state and AXI retirement. Arbitrary parameterizations and full end-to-end retirement accounting remain open.

**Việt.** Đã chứng minh cách giữ chỗ tag trước A, tính duy nhất sau A, xóa đúng tag pending tại D và chặn phát thêm khi ngân hàng tag theo hướng đã đầy. Hai proof riêng của ROB kiểm tra giả định cấp slot. Ba waveform đã phát lại và đối chiếu tag trực tiếp.

[Frozen sources, certificates, and waveforms](../results/runs/axi2tlul-live-eventmask-20261129/bridge-tag-lifecycle/) · [Read-demand certificate](../results/runs/axi2tlul-live-eventmask-20261129/read-interleave/bridge-demand-cfg-formal/)

## Legal TileLink D responses and classification events

The original next-sample assertion `u_sva.as_tag_legal_response_not_orphan` is now `PROVEN` for three- and four-bit TileLink source tags. The proof joins the reserved/issued tag invariant with the state of the orphan and bad-opcode event registers. The legal-device assumption requires DVALID to identify an issued tag with a direction-appropriate opcode. Device-reported `d_error` remains symbolic. A separate, stronger assertion proves both classification flags remain clear during each active legal-device reset epoch.

The final source snapshot produced nine certificates: the two classification assertions for both widths, plus tag encoding, uniqueness, pending partition, non-reuse on A and exact D completion for the four-bit variant. All nine were revalidated from source and all 27 independent DRAT obligations passed. Both widths use four read and four write slots, two contexts per direction, and one-bit AXI IDs.

Two additional `COVERED` witnesses were replayed with no open assumption. The recorded read tag 0 uses AccessAckData and the write tag 4 uses AccessAck. Both handshakes carry `d_error=1` on global step 11. At the following clock sample, step 12, both classification events are zero with reset continuously deasserted across the observed interval. AXI error status and payload accounting are tracked separately.

**Việt.** Đã chứng minh assertion gốc cho tag nguồn 3 và 4 bit. Phản hồi D đúng tag và đúng opcode không phát cờ orphan hoặc bad opcode. Hai waveform đọc/ghi xác nhận điều này ngay cả khi thiết bị đặt `d_error=1`. Phạm vi đã kiểm chứng gồm cấu hình bốn slot đọc, bốn slot ghi và hai context cho mỗi hướng.

[Checked proofs and audited waveforms](../results/runs/axi2tlul-live-eventmask-20261129/legal-d-event-proof/)

## D-channel readiness and reset epochs

Four unbounded properties were proved on the original TileLink response decoder: readiness is low at the sample following a sampled reset, low at the first released sample, high at the next sample of the same reset epoch, and remains high until reset. The proof harness uses the same assertions as the bridge checker and leaves all decoder inputs symbolic except for the declared startup reset. The source audit checked the decoder hash and verified the complete ready path from the top-level clock and reset through the decoder register to the top-level output. The reset assertion and clock edge are evaluated as logical events. The pre-transition state at frame zero is unconstrained.

The legacy second-cycle checker failed when reset asserted again before its consequent. Its counterexample replayed on the isolated original decoder. The corrected assertion aborts an obligation on any intervening reset. The whole-bridge restart cover replayed and the trace audit confirmed reset asserted without a clock at global step 3, between released samples at steps 1 and 4. DREADY was low at both released samples and high at the following clock at step 5. This is an assertion correction. The RTL implements the expected restart.

On the full bridge, a fifth unbounded proof established that a valid D beat reaches the decoder handshake whenever the release schedule permits it. It ran with symbolic AXI and TileLink inputs and without AXI hold or legal-device assumptions. In separate legal-device covers, a write D handshake occurred with AXI R stalled (tag 4), and a read D handshake occurred with AXI B stalled (tag 1). Both covers were replayed and waveform-audited. All five final certificates were regenerated from the saved source and all 15 independent DRAT obligations passed. Unguided searches for the individual temporal assertions on the full bridge timed out. The checked decoder composition and direct integrated handshake proof provide the evidence for this scope.

**Việt.** Đã chứng minh DREADY thấp qua mẫu nhả reset đầu tiên, lên ở mẫu kế tiếp trong cùng đợt nhả reset và duy trì mức cao đến lần reset tiếp theo. Assertion cũ giữ nhầm nghĩa vụ qua một xung reset mới. Assertion đã sửa hủy nghĩa vụ đó. Hai waveform của bridge xác nhận kênh D tiếp tục nhận phản hồi khi R hoặc B đang bị chặn. Phạm vi là mô hình sự kiện số của cấu hình CFG-FORMAL. Điều kiện hệ thống ASM-002 vẫn theo trạng thái trong đặc tả.

[Certificates, decoder wiring audit, counterexample and replayed waveforms](../results/runs/axi2tlul-live-eventmask-20261129/d-ready-contract/)

## AXI write responses and per-ID transaction accounting

For each of the two AXI IDs in CFG-FORMAL, an independent counter tracks accepted AW minus accepted B. An inductive invariant proves that the count equals the number of matching transactions in the two-entry AW skid, the active write engine, busy final-beat ROB slots, and the B output register. A separate assertion proves any visible B has an outstanding AW credit for its BID. The four per-ID proofs include legal and synthetic-error write paths. The bridge assumes only the standard AXI input holds and two ROB facts: any retirement selects a busy slot, and any allocation selects a free slot. Both facts were proved separately on the original write ROB with symbolic ports. The composition audit checked the parameter values, source hash, and interface wiring.

Three more ROB assertions prove that retirement requires a recorded completion or a same-cycle matching D bypass, a final retirement requires capacity in the B register, and the next B occupancy is exactly the unconsumed old response or the newly retired final response. The recorded-completion model also admits the internal synthetic completion used for illegal bursts. All nine certificates reopened from source and all 27 independent DRAT obligations passed.

The general replacement cover and a legal-device cover both replayed. The legal waveform shows a stalled BID 1 at step 14. At step 15 AXI accepted that B while a valid TileLink AccessAck retired the last beat of BID 0 via the completion bypass. At step 16 AXI accepted BID 0. The waveform audit checked both handshakes, row identity, opcode and reset.

**Việt.** Đã chứng minh bảo toàn số giao dịch ghi theo từng AXI ID qua hàng đợi AW, engine ghi, slot cuối và thanh ghi B. Mỗi B đang hiện diện có AW tương ứng chưa nhận B. Hai waveform đã phát lại, gồm ca nhận B cũ cùng lúc phản hồi D của burst kế tiếp nạp B mới.

The proof establishes credit conservation and rules out an unsolicited or overwritten B within this model. Full end-to-end correlation of every W beat and D response to the originating AW, across arbitrary burst shapes and mixed traffic, remains separate. An eventual accepted B depends on device response and Manager readiness.

[Archived sources, nine certificates, and replayed waveforms](../results/runs/axi2tlul-live-eventmask-20261129/write-response-accounting/)

## Write AW ownership and W beat accounting

Six unbounded assertions in exact CFG-FORMAL joined the accepted AW FIFO, the W FIFO, and write ROB allocation. The AW monitor records the accepted head and initializes a nine-bit reference to AWLEN plus one. Each engine W pop consumes one unit. WLAST has no input to this reference. Each pop uses the oldest accepted W word, including a same-cycle bypass. A legal consumed beat produces one real allocation and grant. Exactly the terminal consumed beat allocates a final slot. An illegal burst consumes its declared W count and produces only a terminal synthetic allocation. Every allocated slot uses the ID of its AW owner. The five sequence certificates and the W FIFO certificate reopened from source, and all 18 independent DRAT obligations passed.

The integrated cover replayed two distinct IDs with different lengths. At steps 9 and 10, the two-beat ID 0 burst supplied early and missing WLAST, respectively. The one-beat ID 1 burst finished at step 11. An independent trace walk consumed the observed AW and W handshakes using FIFO order and matched the three real allocations to accepted TileLink Put requests by source tag and data. All three expected Put requests were observed.

The [configuration and source audit](../results/runs/axi2tlul-live-eventmask-20261129/write-beat-accounting/matched-bridge-evidence.json) matches the same ten RTL files and parameter set to the existing W payload/mask, A issue order, D completion, and AW/B credit certificates. These results provide checked links across the write path. The general transaction-level comparison of B to the exact originating AW with all downstream response order and error combinations remains open.

**Việt.** Đã chứng minh bộ đếm theo AWLEN, thứ tự lấy W từ FIFO, AXI ID của slot và vị trí slot cuối cho mọi lịch đầu vào trong CFG-FORMAL. Waveform có burst hai beat với WLAST sai, tiếp theo là burst một beat của ID khác. Ba Put đã được đối chiếu theo tag và dữ liệu.

[Six certificates and audited waveform](../results/runs/axi2tlul-live-eventmask-20261129/write-beat-accounting/cfg-formal/)

## Write D-to-B status lineage and response ordering

The full-bridge reference records accepted write D completions by issued tag and joins the resulting error token to the allocated slot. A synthetic final slot starts completed with an error. The reference collects errors through the selected write context until its final beat retires. It then compares BVALID, BID, and BRESP with the expected response. A separate assertion checks that a retirement bypass consumes the externally accepted D for that same issued slot.

Both assertions proved in CFG-FORMAL under two device contracts. The first permits any response timing, order and error bit on issued tags with direction-appropriate opcodes. The second permits any opcode on issued tags, including repeated wrong-opcode responses. A wrong write opcode contributes to SLVERR even with `d_error=0`. The proof uses the separately discharged busy-retirement and free-allocation cuts, plus the proved upstream read-demand range. All four certificates reopened from source and 12 independent DRAT obligations passed.

Two audited witnesses exercise the same two-beat write at `0x100` followed by a one-beat write at `0x200`. The D responses arrive in reverse order. The response for `0x100` alone has an error.

| AXI IDs | Observed B handshakes | Evidence |
|---|---|---|
| 0, 0 | At step 14 BID 0 returns SLVERR. The second burst's BID 0 returns OKAY at step 16 after a stall. | [Same-ID replay](../results/runs/axi2tlul-live-eventmask-20261129/write-error-lineage/cover-final-reverse/) |
| 0, 1 | At step 12 BID 1 returns OKAY before either D response for BID 0. At step 16 BID 0 returns SLVERR. | [Distinct-ID replay](../results/runs/axi2tlul-live-eventmask-20261129/write-error-lineage/cover-final-distinct-ids/) |

The distinct-ID trace matches REQ-FUNC-009 and DEC-015, which permit overtaking. REQ-FUNC-016 says “every earlier slot of the write table,” which can be read as a global ordering requirement. The replay rules out that reading for the supplied RTL. Interpreting the phrase as earlier slots in the same ID context reconciles the two requirements. The design specification remains as supplied. This path proof uses issued tags and excludes stale or unissued D tags from the device contract. Exact-once delivery under permanently stalled channels is outside this safety proof.

**Việt.** Đã chứng minh BRESP theo lỗi của các phản hồi D thuộc đúng slot và burst, kể cả trường hợp sai opcode. Khi cùng ID, B giữ thứ tự AW dù D trả ngược. Khi khác ID, burst sau có thể trả B trước, đúng DEC-015. Cách diễn đạt “every earlier slot” trong REQ-FUNC-016 cần được hiểu theo cùng ID để nhất quán với quyết định này.

[Source snapshots and checked certificates](../results/runs/axi2tlul-live-eventmask-20261129/write-error-lineage/)

## Historical baseline before event-mask execution

**DUT formal verification did not complete.** The installed frontend accepts the RTL `$bits` sized casts. The most recent recorded attempt used the archived G0 input snapshot and stopped at the asynchronous reset event list before property elaboration, so PDR did not start. The refreshed live input set has not yet had a DUT proof run; its plan is pending sign-off. This is `UNSUPPORTED/NOT RUN`, not a pass, counterexample, or RTL bug finding.

**Chưa hoàn tất formal verification cho DUT.** Frontend đã nhận sized cast `$bits`. Lượt chạy gần nhất được ghi nhận dùng snapshot G0 lưu trữ và dừng ở event list reset bất đồng bộ trước bước tạo property, nên PDR chưa chạy. Bộ đầu vào live vừa đồng bộ chưa được chạy proof DUT; kế hoạch đang chờ duyệt. Trạng thái là `UNSUPPORTED/NOT RUN`, không phải pass, counterexample hay lỗi thiết kế RTL.

## Work completed / Công việc đã hoàn tất

- Recorded user approval of CFG-FORMAL and the SVA scope at G0.
- Synchronized all ten RTL files from the selected live source worktree; SHA-256 matched 10/10. The refreshed specification SHA-256 matches the live source copy. The former G0 inputs and evidence remain archived.
- Created `axi2tlul.q3a` with 32-bit data/address, AXI ID width 1, four read/write slots, two read/write ID contexts, TL source width 3, A-user width 18, array storage, and arbiter mode 0. Modes 1 and 2 remain to be separately elaborated.
- Authored 35 SVA records: 3 AXI input-stability assumptions, 23 assertions, and 9 cover declarations. Q3AFORMAL property discovery on `axi2tlul_sva_syntax.q3a` returned exit code 0 and enumerated the records. This is only a syntax/interface check because that project uses an unconstrained stub instead of the DUT.
- Extended Q3AFORMAL to resolve direct packed-signal `$bits` queries in sized casts, added parameterized PDR regression tests at widths 3 and 5, and retained a supplementary development-profile test for function-local packed signals.
- Installed the updated R17 executable after saving the previous executable and its hash. The installed build identity and rollback copy are recorded under `results/runs/run-rtl-formal-bits-support-20261129-120300/`.
- Re-ran source/property discovery and PDR on the installed executable using the G0 input snapshot. Both pass the `$bits` locations and stop before model construction at the asynchronous reset event control. Exact commands and logs are retained; this is not a run on the refreshed live inputs.

## Formal run record / Bản ghi lệnh

| Run | Command/result | Meaning |
|---|---|---|
| `results/runs/run-rtl-formal-preflight-20261129-101427-da58490c/` | Real project `properties`: exit 2; diagnostic `$bits requires a supported packed data type`. Syntax-only properties: exit 0, 33 records at that earlier SVA revision. | Initial source/property preflight; earlier SVA revision. |
| `results/runs/run-rtl-formal-attempt-20261129-101654-519dd71d/` | First PDR invocation was rejected because `--timeout-ms` was placed after engine options. | CLI usage error, not a design or tool defect; retained for audit. |
| `results/runs/run-rtl-formal-attempt-20261129-101709-9404958c/` | Corrected PDR command: exit 2, status `UNSUPPORTED`, parse diagnostic at `m_vlsit_axi2tlul_arb.sv:139:28`. | PDR did not start; no proof or DRAT artifact exists. |
| `results/runs/run-rtl-formal-bits-support-20261129-120300/` | Updated installed build: two `$bits` casts are accepted; actual project property discovery and PDR now stop at `m_vlsit_axi2tlul_arb.sv:203:33` on asynchronous reset. | `$bits` blocker resolved. DUT proof still did not start; no DUT proof, DRAT, counterexample, or waveform exists. The installed-build PDR smoke test for `$bits(signal)` is `PROVEN` and both certificates are independently revalidated at widths 3 and 5. |

The attempts listed in the historical run table used the G0 input snapshot. The user subsequently selected the live worktree; that RTL and its specification are now the active example inputs and match the source hashes. At the time of those attempts, the refreshed live inputs did not yet have a DUT proof. The active plan is Revision 0.4 and awaits user sign-off. Detailed deltas are in `LIVE_SOURCE_REVIEW.md`.

Installed tool build: `642cbd95bdfdded0de2baba9619540152da7a134158c590dee2cf3ebffd80c5e`. The previous executable is preserved in the new run folder for rollback. No formal engine memory peak was measured because the DUT engine never launched. No DUT waveform or GUI replay could be produced. See `Q3AFORMAL_TOOL_ISSUES.md` for the resolved `$bits` issue and the still-open asynchronous-reset limitation.

## Implemented SVA versus plan / Đối chiếu SVA với plan

The [property inventory](../verification/PROPERTY_INVENTORY.csv) maps plan requirements to the active assertions and covers. Several transaction, arbitration, capacity, and error cases have checked proofs or replayed witnesses as documented above. Major remaining work includes whole-bridge transaction accounting across arbitrary traffic and burst shapes, valid-payload X/Z beyond the checked bound, and bounded latency/throughput checks under explicit device conditions.

[Bảng property](../verification/PROPERTY_INVENTORY.csv) đối chiếu yêu cầu với assertion và cover hiện có. Các phần còn mở gồm đếm và ghép beat đầu-cuối với burst tổng quát, kiểm tra X/Z trên payload hợp lệ ngoài giới hạn đã chạy, và kiểm tra latency/throughput với điều kiện thiết bị được khai báo rõ.

## Specification assumptions and scope

ASM-002, ASM-004, and ASM-006–017 remain marked open in the live specification unless a normative requirement resolves the behavior. ASM-007 is superseded by DEC-022, which requires zero read data for device errors, wrong opcodes, and illegal bursts; the ledger wording should be reconciled by the specification owner. The live plan adds bounded-priority checks for CFG-RDLIM/CFG-WRLIM. The refreshed plan is not yet approved.

ASM-002, ASM-004 và ASM-006–017 vẫn được giữ trạng thái mở trừ khi yêu cầu quy phạm mới đã giải quyết rõ hành vi. Lượt thử hiện tại chưa chạy đến các property này. Liveness end-to-end và REQ-VER-001 chỉ dành cho simulation nằm ngoài mục tiêu Q3AFORMAL đã duyệt. Cấu hình dự kiến là một instance CFG-FORMAL 32-bit; không chứng minh mọi parameter hợp lệ của IP.

## Next technical action

Complete whole-bridge transaction accounting and tighten the still-open reset, error, and performance bounds. Preserve each run's model, assumptions and parameter scope when mapping its evidence to the plan.

Hoàn thiện ghép giao dịch đầu-cuối với mọi dạng burst và mở rộng các giới hạn còn mở. Tiếp tục mở rộng các ca reset, latency và throughput có giới hạn. Ghi rõ mô hình, giả định và tham số của từng bằng chứng.
