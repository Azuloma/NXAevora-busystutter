<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
<!-- Copyright 2026 the NXAevora contributors -->

# C2a, the report writes batched

The first slice of `graphics-path-plan.md`'s C2, the direct draw interface, taken where C1a left a measured gap. C1a found
the two report handlers still about 4.5 ms after the release queue left them. This unit skips the Maxwell report method
words for the made-up reports and writes the four transform feedback count reports, which are the same value at
consecutive addresses, as one 16-byte write. It is worth about 0.45 ms of the frame, below C2's 1 ms exit; the switch is
`nvn_report_words` (0 direct, 1 the method words, default 0).

## The mechanism

`nvnCommandBufferEndTransformFeedback` records one `NVN_OP_TRANSFORM_FEEDBACK`, and the replay built Maxwell method
words for it with `nvn_xfb_words`: one enable method and four `REPORT_STREAMING_BYTE_COUNT` report semaphore methods. A
`REPORT_COUNTER` op builds one to four more through `nvn_report_counter_words`. Each report reached `query_get`,
`counter_report`, `report_write` and the C1a direct write, so the values and the write were already CPU-decided, and the
words only carried them to `maxwell3d_method`.

With `nvn_report_words=0`, `replay_host_transform_feedback` and `replay_host_report_counter`
(`gpu/nvn/nvn_native.c`) ask the engine for the same reports directly:

- `maxwell3d_xfb_end_direct` (`gpu/maxwell/engines.c`) sends the enable method, then computes `counter_report`'s
	made-up `REPORT_STREAMING_BYTE_COUNT` value once. The four reports are at `addr + 4 (i + 1)`, so they are one 16-byte
	`gpu_release_write_direct` of the value repeated four times. The word path wrote four separate 4-byte reports.
- `maxwell3d_report_only` writes one plain report counter from the type's query word (its report selector and short
	bit), so a type still builds and sends its words, and the timestamp and multi forms keep theirs.

The values, the order and the release queue fallback are unchanged: `gpu_release_write_direct` still falls back to
`gpu_release_write` when a pending result or render target covers the bytes, and the batched range is the four adjacent
words the four reports cover. `r3d_pending_flush` runs first, as a report semaphore method word flushes a held draw, and
all four addresses are kept in the made-up ring that a render enable checks.

## The measurement

The steady village, the same save and script
(`7000:1,7300:0,11000:1,11300:0,15000:1,15300:0,19000:1,19300:0`), the measured clean build (exe sha `C3E07E05...`; the
final rebuild after the comment edits, sha `71AF0EBB...`, is the same code), three interleaved pairs on, off, on, off,
on, off, 45 s each. The last steady window of each run:

| run | `nvn_report_words` | frame median ms | gpu_ms | draws |
| --- | --- | --- | --- | --- |
| words | 1 | 21.712 | 18.078 | 1136858 |
| direct | 0 | 20.970 | 17.365 | 1137000 |
| words | 1 | 21.818 | 18.116 | 1136821 |
| direct | 0 | 20.810 | 17.247 | 1136912 |
| words | 1 | 21.150 | 17.590 | 1136899 |
| direct | 0 | 21.438 | 17.904 | 1136869 |

The direct runs are 20.97, 20.81 and 21.44 ms against 21.71, 21.82 and 21.15 ms for the method words, and `gpu_ms` 17.37,
17.25 and 17.90 against 18.08, 18.12 and 17.59. The means are 21.07 against 21.56 ms and 17.51 against 17.93 ms, about
0.45 ms of the frame and 0.42 ms of the GPU thread's CPU. An earlier pair of 60 s runs gave 20.81 against 21.25 ms and 17.17 against 17.55 ms. One later 60 s
pair gave 22.06 against 21.78 ms, inside the drift of the afternoon, so the win is read from the interleaved pairs.

The picture: the 60 s end shots of both switches differ by 0.16 and 0.27 of 255 mean absolute. Every measured run had
`faults=0`, `dropped=0`, `missing=0` and `shown=1`, and the draw counts agree within 0.1 percent.

## Reading

Skipping the method words alone is neutral: a build with the direct path but four separate report writes measured 21.31
against 21.29 ms, so the word build, the stream decode and the four Maxwell methods are under the noise. The win is the
batch: one write instead of four pays one pending check, one `gmem_before_write` and one `gmem_written` instead of four,
about 0.5 us a write and 332 ends a frame. That also explains C1a's remaining 4.5 ms: it is the report write path, not
the Maxwell hop, and the batched write is the smallest form of it.

C2's exit (the `maxwell3d_method` and `method_acts` points leave the recording, the frame falls 1 ms or more) is not
reached: the hop is small for these ops. The direct entry and the batch stay because they move the frame, as C1a did
below its own exit. The report counter's single write still pays its own check and write; a game that reported the four
buffers separately would not batch them, but this one reports the same made-up count four times.

The batch assumes the four count reports are the same value. They are: `counter_report` makes `REPORT_STREAMING_BYTE_COUNT`
up from `g_draws` and the reset base, which cannot change between the four consecutive reports of one op. A game that
reset a counter between them would need the four writes back.

## Files

`engine/src/nx/gpu/nvn/nvn_native.c` (the two replay handlers), `gpu/nvn/nvn_params.{c,h}` (the query word of a report
counter type), `gpu/maxwell/engines.c` (`maxwell3d_report_only`, `maxwell3d_xfb_end_direct`), `gpu/gpu.h` (the
declarations), `gpu/vk/release.c` (`write_timed` takes no clock read or note call when the probes are off) and
`runtime/settings.txt` (the setting).
