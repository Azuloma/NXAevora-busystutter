<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
<!-- Copyright 2026 the NXAevora contributors -->

# C0, the frame timeline

The measurement-only workstream of `graphics-path-plan.md`, "C0, the frame timeline". A temporary log-only probe split
the steady village's frame into named buckets. It found that two kinds of op, transform feedback's end and the report
counter, take about 7 ms of the 22.6 ms frame, almost the whole gap to 60 FPS. The probe was reverted. This file records
the method, the table and the decision.

## The probe

`nvn_native.c` grew a temporary probe behind `SNX_ARCEUS_FRAME_TIMELINE=1`, log only. It read the clock at the present's
post, at `frame_run`'s entry, around the setup, the replay, `frame_end`, the present and `frame_finish`, and inside the
replay around each draw's bind sends, its own words and its other work. It also timed the direct Maxwell method of a
non-draw op, a render target bind and a GPU op, the GPU ops by op code, and transform feedback by its kind, and the
guest's `nvnSyncWait`. It wrote one line each 600 presents. It was then reverted with `git checkout`, the source was
rebuilt clean and `ctest` was 294/294 (5 skipped).

The runs were the same village save and the script of the last units, on the clean `main` source plus the probe:
`--script="7000:1,7300:0,11000:1,11300:0,15000:1,15300:0,19000:1,19300:0"`. A 90 s run and a 60 s run gave 44.4 to
45.0 FPS in the steady windows, the same as the quiet build, so the probe's cost is small. Every run had `faults=0`,
`dropped=0`, `missing=0`, `shown=1`.

## The table

Steady village, 600 presents a window, ms a frame (the two windows of the 60 s run):

| bucket | ms | ms |
| --- | --- | --- |
| period, post to post | 22.871 | 22.575 |
| queue, post to `frame_run` | 0.009 | 0.008 |
| setup | 0.007 | 0.007 |
| replay, `frame_replay_lists` | 19.242 | 18.890 |
| the replay less its draws (`ops`) | 3.873 | 3.827 |
| a draw's bind sends | 5.303 | 5.211 |
| a draw's own words | 1.674 | 1.628 |
| a draw's other work | 0.052 | 0.051 |
| a non-draw op's direct method | 0.681 | 0.677 |
| a render target bind | 0.137 | 0.128 |
| GPU ops, all | 7.523 | 7.367 |
| - transform feedback, end | 5.502 | 5.363 |
| - transform feedback, begin | 0.442 | 0.443 |
| - report counter | 1.524 | 1.508 |
| - clear depth, clear/copy texture, bind image | 0.055 | 0.053 |
| `frame_end` | 0.005 | 0.005 |
| present (`frame_show`) | 0.097 | 0.097 |
| `frame_finish` | 0.004 | 0.003 |
| guest, the period less the GPU thread's work | 3.507 | 3.565 |
| the guest's `nvnSyncWait` (inside the guest part) | 10.972 | 10.872 |
| draws a frame | 1894.8 | 1892.2 |
| methods a frame | 5340.7 | 5338.8 |

The transform feedback counts are 332 begin and 332 end a frame; the report counter is 488 a frame. An end is 16.5 µs
for its four reports, and a counter is 3.1 µs for its one: the same release path, four times.

## Reading

The recording is 18.9 to 19.2 ms of a 22.6 to 22.9 ms frame, as the earlier units found. Its parts are the draw
translation at 7.0 ms (the bind sends, the draw's own words and the check), the op walk and the cheap binds at 3.8 ms,
and the GPU ops at 7.4 ms. The gap to 60 FPS is 6.9 ms, and the GPU ops are larger than it: the transform feedback's
end and the report counter alone are 6.9 to 7.0 ms.

The guest waits 10.9 ms in `nvnSyncWait` while the GPU thread records, so the guest is not the bound. The present and
the frame's end are under 0.1 ms.

## The mechanism

`nvnCommandBufferEndTransformFeedback` becomes one enable method and four `REPORT_ONLY` semaphore queries
(`nvn_params.c`, `nvn_xfb_words`, `NVN_XFB_METHOD_REPORT`). A `REPORT_COUNTER` op is one more such query. Each query
reaches `report_write` in `maxwell/engines.c`, then `gpu_release_write` in `gpu.c`, then `vk_release_write` in
`vk/release.c`, then `release()`. That enqueues a guest-visible write behind the pending GPU work: `release()` calls
`vk_submit_number`, `vk_buf_pending_any` and `vk_gfx_image_in_flight`, takes `g_rlock`, calls `rix_track` and `pend_add`
and queues the release for the release thread.

The counts are made up on the CPU in `counter_report` (three vertices a draw for vertices generated, 1000 for the
others; only samples passed is counted for real). So the value is already known and the write is small, but every one
pays the release queue's bookkeeping: 332 ends times four reports plus 488 counters are 1816 releases a frame, at 3 to
4 µs each. That is the 7 ms.

## The decision

The first code change is a direct report write. When no pending GPU result covers the report's address and no queued
release overlaps it, the GPU thread writes the bytes to guest memory itself and stamps them as a GPU-side write
(`gpu_mem_written`), instead of queueing a release. Otherwise the release queue stays as it is. The four reports of a
transform feedback end and the report counter are the first callers.

Expected: the transform feedback end and the report counter buckets fall from 7.0 ms to under 0.5 ms, and the frame from
22.6 to about 16.5 ms, 60 FPS, if the pending test passes for these small control writes. This is a smaller unit than
C1's pool mirror and does not need it, so it runs before C1 as C1a. C1, C2 and C3 follow as planned.

Exit: the two buckets under 0.5 ms, the steady frame under 16.7 ms, `faults=0`, `dropped=0`, `missing=0`, and the report
values unchanged. A stale report is a count, not a picture byte, so the PPM check will not see a wrong one: the unit
checks the report values against the release-queue path on the same run (a temporary log of the written reports) as well
as the picture.

## Caveats

- The probe adds about 0.0 to 0.2 ms a frame: the period is 22.6, the quiet build's is 22.4 to 22.5 at the same save.
  The buckets are wall-clock sums on the GPU thread and compare within one build.
- The `ops` bucket is the op stream outside the draws: `nvn_oplist_next`, the switch, the texture/buffer/state bind
  stores and the calls. It was not split further because the decision does not need it.
- The 332 ends a frame come from the 333-draw 64x64 target that captures transform feedback per draw (target
  `43ac64000` in the pass census).
- The probe's line names the GPU ops by `NvnOpCode`; a GPU op that the replay refuses is still timed, but no run refused
  one (`faults=0`).
