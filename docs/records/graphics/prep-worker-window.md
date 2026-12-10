<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
<!-- Copyright 2026 the NXAevora contributors -->

# The prep worker's run-ahead window, slice 1.6

Slice 1 sized the input a worker would prepare and slice 1.5 sized its constant data. Neither measured the thing that
decides whether a worker can win: how much of the producer's own work between two draws the render can hide behind, and
whether the next draw's constant writes overwrite the bytes a draw running on the worker still reads. This probe
measures both on the current build. It is a temporary read-only probe, reverted like slices 1 and 1.5.

## The probe

The probe lives in `r3d_pending_flush` (`gpu/maxwell/engines.c`) and is off unless `SNX_ARCEUS_PREP_WINDOW` is set. It
times, between one draw's render and the next, the producer's work with no renderer call in it (the window a worker
could render in), and it times the renderer call itself. Each window is one draw, because the front end already defers
every draw to its flush.

For the constant data it records the bytes the draw's own used stages read, `cb_range` over the slots of each used
stage's `cbuf_mask`, from `cb_prefetch` (`gpu/vk/render.c`). Each `r3d_const_flush` (`gpu/maxwell/maxwell3d.c`) then
compares the write it is about to make with the ranges of the draw just rendered, and counts a conflict when the bytes
overlap. This is the wait a worker would need if the replay keeps the deferred order.

The source was rebuilt, two 60 s village runs were made, and the probe was reverted with `git checkout`. The clean
source was rebuilt afterwards and `ctest` passed 294 of 294 (5 skipped).

The runs are the village save and the script of the last units, 60 s, `--nvn_measure=1`,
`--script="7000:1,7300:0,11000:1,11300:0,15000:1,15300:0,19000:1,19300:0"`. Every run had `faults=0`, `dropped=0`,
`missing=0`, `shown=1`. The steady village is the windows after the area load.

## The table

Steady village, one 5 s window each, the second run (the first run's windows agree on the window and the render):

| window | draws | window us | render us | window / render | const writes | conflicts | write bytes | conflict bytes |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 27.76 s | 384163 | 4 | 8 | 55% | 1336798 | 816 | 5.36 MB | 4896 |
| 32.76 s | 393657 | 4 | 8 | 55% | 1368802 | 832 | 5.49 MB | 4992 |
| 37.76 s | 394531 | 4 | 8 | 54% | 1369330 | 831 | 5.49 MB | 4980 |
| 42.76 s | 391635 | 4 | 8 | 55% | 1360104 | 825 | 5.45 MB | 4956 |
| 47.76 s | 394057 | 4 | 8 | 56% | 1368790 | 836 | 5.49 MB | 5016 |
| 52.76 s | 394023 | 4 | 8 | 55% | 1368331 | 832 | 5.49 MB | 4992 |

The second run's steady frame was `gpu_ms` 20.0 to 21.0 and `frame_ms` median 23.9 to 24.5, 41.2 to 41.8 FPS, inside
the build's usual band. The load windows before 19 s carry the area load: window 41 to 649 us against a render of 11 to
19 us, the texture and buffer uploads, and were left out.

The byte conflicts are per draw: about 830 of 390,000 writes a window, 0.21 percent, and about 5 KB of 5.5 MB written,
0.09 percent. The buffer-level table is not a conflict: all cbind ranges overlap because the game binds large buffers,
but each shader's `cbuf_max` limits the bytes it reads, and the next draw writes a different part of the ring.

## Reading

The producer's work between two draws is about half the renderer call: 4 us against 8 us a draw. At about 1,890 draws a
frame that is 7.6 ms of producer work a frame, the constant decode, the pass and state words, the recorder calls that
are not the draw, and the wait for the release and the other threads, which a worker rendering the previous draw can
hide. The renderer call itself has been 12.5 to 13.4 ms a frame in slice 1's probe; the 8 us a draw here is 15.1 ms a
frame and is the same call, so the window and the render together account for the GPU thread's whole draw path.

The constant writes do not block the run-ahead in the steady village. Consecutive draws bind overlapping large buffers
but read small ranges, and the next draw's constants are written to other bytes: 0.21 percent of draws have a write that
lands in the draw a worker would still be reading. A worker that waits at every constant upload, as slice 1.5 proposed,
would therefore wait for nothing on 99.8 percent of draws and lose the overlap; the wait can be narrowed to the writes
that actually hit the in-flight draw's ranges. The probe also confirms slice 1.5's deferred order is enough: the
register file of the held draw does not change before its flush.

## The decision

Go stays, and the worker's wait narrows. The producer has about 4 us a draw of work the render can hide, and the
constant writes conflict on 0.21 percent of draws, so a worker can run ahead across draws and only wait when a write
hits the draw it is rendering, when another renderer callback must record next, or at submit, present, reset,
`mem_changed` and the syncwait. The next unit is that worker, behind `nvn_draw_worker` (default 0), with
`faults=0`, equal draw counts and a near-zero PPM difference as the check; if the frame does not move it is reverted and
recorded as unit 50 was.

The replay's query and report ordering still needs the same guards as unit 49: a submission that copies a query range
must stay on the recording slot, and a release must not be submitted before the draw it follows is recorded. The worker
holds `vk_lock` across its draw for that reason.
