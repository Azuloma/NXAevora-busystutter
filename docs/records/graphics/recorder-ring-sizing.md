<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
<!-- Copyright 2026 the NXAevora contributors -->

# The sequenced recorder ring's size, slice 3.0

The plan (`recorder-ring-plan.md`) asks for a read-only probe before any sequencer code. The probe sizes the ring
packets a draw emits, the bytes they take, the packets outside draws, the cache lookups a draw makes under `vk_lock`,
and the cost of a two-stream merge decision. This is slice 3.0. It is a temporary probe, reverted like the slices
before it. The exit is a table of packets a draw and a yes or no on whether the merge is far below the 8 us render.

## The probe

The probe is in `record.c` and is off unless `SNX_RING_SIZING` is set. It counts every `rec_push` packet by whether it
is inside a `vk_render_draw` window (`renderer.c` `vkr_draw` marks the window) or outside it, with the packet's ring
bytes. It counts the calls a draw makes to the caches the plan names (`vk_buf_get_input`, `vk_buf_copy_writable`,
`vk_pipeline_get_deferred`, `stage_set_`, `copy_restrided`). At each present it times a synthetic merge of two
interleaved sequence streams and logs one line every 300 presents.

The source was rebuilt, two 60 s village runs were made with the probe on, one with it off, and the probe was reverted
with `git checkout`. The clean source was rebuilt afterwards, so the deployed exe is the clean build, and `ctest`
passed 294 of 294 (5 skipped).

The runs are the village save and the script of the last units, 60 s, `--nvn_measure=1`,
`--script="7000:1,7300:0,11000:1,11300:0,15000:1,15300:0,19000:1,19300:0"`. Every run had `faults=0`, `dropped=0`,
`missing=0`, `shown=1`, exit 0. The steady village is the windows after the area load, which ends at 19 s.

## The table

Steady village, one 300 present window each, the second run:

| window | draws/frame | pkts/draw | KB/draw | max pkts | max KB | out pkts/frame | out KB/frame | cache/draw | merge ns/pkg | merge ns/draw |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 27.68 s | 1872.6 | 9.08 | 1.23 | 60 | 14.44 | 779.0 | 68.73 | 4.96 | 0.79 | 7.2 |
| 34.27 s | 1896.8 | 9.00 | 1.22 | 60 | 15.08 | 778.8 | 68.72 | 5.00 | 1.39 | 12.5 |
| 40.85 s | 1893.0 | 9.01 | 1.22 | 61 | 14.94 | 778.6 | 68.72 | 5.00 | 0.82 | 7.4 |
| 47.40 s | 1893.4 | 9.00 | 1.22 | 61 | 14.70 | 778.8 | 68.71 | 5.00 | 0.76 | 6.8 |
| 53.94 s | 1892.0 | 9.01 | 1.22 | 60 | 14.72 | 778.9 | 68.72 | 5.00 | 0.79 | 7.1 |
| 60.53 s | 1895.6 | 9.00 | 1.22 | 61 | 14.91 | 778.9 | 68.73 | 5.00 | 0.79 | 7.1 |

A draw emits about 9 packets and 1.22 KB, and one draw in the window is larger, up to 61 packets and 15 KB. At about
1,893 draws a frame that is about 17,000 packets and 2.26 MB a frame inside draws, plus about 779 packets and 69 KB a
frame outside them, about 17,800 packets and 2.33 MB a frame in all. The caches the plan names are called 5 times a
draw, about 9,500 times a frame.

The load windows before 19 s are the area load: 1,087 to 1,128 draws a frame, 9.8 packets a draw, and a worst draw of
570 packets and 54 KB. The title windows have 26 draws a frame and 15.5 packets a draw. Both were left out of the
table.

## Reading

The merge is far below the render. One decision is 0.76 to 1.39 ns, and the draw's own run of 9 packets is 6.8 to
12.5 ns, against the 8 us render a draw from slice 1.6. Even one decision per packet costs about 14 us a frame, 0.07
percent of the 21.8 ms frame, and one decision per draw run costs about 1.5 us a frame. Every packet goes to one
command buffer, so it is order-bound either way. What the sequencer needs is the run boundary, one per draw, and the
run is short enough (9 packets) that a per-packet decision is also cheap.

The split that matters for the worker is the in-draw and outside-draw one. About 96 percent of the packets are inside
`vk_render_draw` and would move to the worker as one contiguous, internally ordered run a draw. The remaining about 4
percent, 779 packets a frame, stay on the GPU thread in op order, with the slot begin and end, the submit, the present,
the reset, the query owner and the transform feedback counter merge. That is the stream the consumer interleaves with
the moved runs.

The probe costs little. The steady `gpu_ms` was 17.98 to 18.28 with the probe against 17.83 to 18.03 without it, and
`frame_ms` median 21.79 to 21.83 against 21.53. The first probe run after the build was slower (20.1 ms), before the
shader and pipeline caches warmed, and was not used.

## The decision

Yes, the merge is far below the 8 us render, so slice 3.0's exit is met and the plan continues. Slice 3.1 is the
one-producer sequencer with the current path as the default, proved on the serial path by an unchanged frame, unchanged
shots and `ctest`. The worker stays slice 3.2.

The run files are `rs2on.out`/`rs2on.log` (probe on), `rs1off.out` (probe off) and `rs1.out`, in
`C:\Users\Azunel\AppData\Local\Temp\opencode\busy\`.
