<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
<!-- Copyright 2026 the NXAevora contributors -->

# C1a, the report writes

The first code change of `graphics-path-plan.md`, the finding of C0. It writes a report counter or a transform feedback
count report to guest memory on the GPU thread when no pending GPU result or queued release covers its bytes, instead
of queueing it through the release thread. It is a real but small win: the frame falls by about 1.6 to 2 ms, not the
7 ms that C0 expected, because the release queue was only a part of what the report op costs. The switch is
`nvn_report_direct`, on by default, off for the old queue.

## The mechanism

`nvnCommandBufferEndTransformFeedback` becomes one enable method and four `REPORT_ONLY` report semaphore queries
(`nvn_params.c`, `nvn_xfb_words`). `nvnCommandBufferReportCounter` becomes one or four more, and a report value one.
Each query reaches `counter_report` in `maxwell/engines.c`, whose value is made up on the CPU: the payload, a draw
count, or 1000. It went through `report_write` -> `gpu_release_write` -> `vk_release_write` -> `release()`, which takes
`vk_lock`, publishes the linear result, puts storage images and compute batches aside, takes `g_rlock`, indexes the
payload's words, counts its pages and hands it to the release thread through the queue. In the steady village that was
1816 releases a frame, each about 0.9 us of queue bookkeeping and later landing.

The report bytes are not decided by GPU work, so the queue buys no value. A direct write is safe when nothing that could
land later covers the same bytes. `vk_release_write_direct` checks that on the GPU thread without `vk_lock`, the same
way `vkr_before_write` does: no storage image result anywhere (`g_gfx_img_any`), no page of `g_pend_any` over the range
(graphics results, compute results and queued release payloads), and no render target page (`vk_rt_pages_hit`). Then it
runs the same `write_timed` steps as a landing (`gmem_before_write`, `gmem_write_raw`, `gpu_mem_written`). Otherwise
the report keeps the queue, which preserves stream order against the result or release it meets. Reports whose value
comes from the GPU are untouched: a samples-passed count still goes through `samples_report` and
`vk_release_samples`, and a plain semaphore release, a DMA completion semaphore and a syncpoint increment still go
through `release()`.

Files: `gpu/renderer.h` (a `release_write_direct` hook), `gpu/gpu.c` and `gpu.h` (`gpu_release_write_direct`),
`gpu/vk/release.c` (`vk_release_write_direct`), `gpu/vk/renderer.c` (the hook), `gpu/maxwell/engines.c` (`counter_report`
asks for the direct write, `query_get` RELEASE does not), `runtime/settings.txt` (the setting). The Vulkan release test
gained a stand-in for the two new symbols, and the three Maxwell tests that link `engines.c` gained a
`gpu_release_write_direct` wrapper.

## The measurement

The steady village, the same save and script (`7000:1,7300:0,11000:1,11300:0,15000:1,15300:0,19000:1,19300:0`), the
same clean build (deployed exe sha `5C1AA556...`), four 45 s runs interleaved on, off, on, off to cancel drift. The two
steady windows of each run, the last one at 40.6 to 43.1 s:

| run | `nvn_report_direct` | frame median | gpu_ms | guest_ms | draws |
| --- | --- | --- | --- | --- | --- |
| on | 1 | 21.766 | 17.370 | 4.622 | 948495 |
| on | 1 | 21.193 | 17.610 | 2.849 | 1136837 |
| off | 0 | 22.988 | 18.593 | 4.847 | 949829 |
| off | 0 | 22.419 | 18.775 | 2.869 | 1136874 |
| on | 1 | 21.777 | 17.184 | 4.745 | 928889 |
| on | 1 | 21.522 | 17.805 | 2.992 | 1136881 |
| off | 0 | 24.039 | 19.458 | 4.888 | 963690 |
| off | 0 | 23.542 | 19.914 | 2.918 | 1136872 |

The last steady window is 21.2 to 21.5 ms with the direct write against 22.4 to 23.5 ms without it, and the GPU
thread's own time falls with it (17.6 to 17.8 against 18.8 to 19.9 ms). The guest and the draw count are the same.

A temporary per-op timer (removed) measured the two handlers: an EndTransformFeedback 8.10 us with the direct write and
9.69 us with the queue, a report counter 3.70 against 3.78 us. At 332 ends and 488 counters a frame that is about 4.5 ms
against 5.0 ms, so the queue was about 0.5 ms of the 7.0 ms bucket that C0 attributed to it. The rest of the op is the
word build and decode, the four Maxwell methods, `query_get`, and the guest write with its write stamp, which both
paths pay.

The picture: the 60 s end shots of both switches, `c1a_on2.ppm` and `c1a_off2.ppm`, are 2560 x 1440 and differ by a
mean absolute difference of 0.09 of 255. Every measured run had `faults=0`, `dropped=0`, `missing=0`, `shown=1`. The
report values are made by the same `counter_report` computation in both paths; the switch changes only when they land,
and the pending and overlap test sends a report to the queue whenever a result or an earlier release could write over
it. The drawn counts agree within 0.03 percent.

## Reading

C1a removes the release queue from the report path and is worth about 1.6 to 2 ms of the frame. It does not reach the
plan's exit for C1a, a frame under 16.7 ms and the two buckets under 0.5 ms. The two handlers are still about 4.5 ms
because most of their time is the per-report work that surrounds the write, not the queue. C0's estimate that the
release queue was 7.0 ms was high; the queue was about 0.5 ms.

The next lever is C1, the memory path, as the plan orders it. The report op's remaining cost is a candidate for a later
pass of C2's direct interface, which is about the same replay words.
