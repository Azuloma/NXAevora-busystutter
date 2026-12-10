<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
<!-- Copyright 2026 the NXAevora contributors -->

# The prep worker's constant data, slice 1.5

The sizing probe of `prep-worker-plan.md` left one input out: the draw reads its constant buffers from guest memory, and
the replay writes that memory during the same frame. A worker that runs ahead must either copy the bytes or be ordered
against the replay's writes. This probe measures the bytes, to decide which. It is a temporary read-only probe, reverted
like slice 1. Record in `prep-worker-const-data.md`.

## The probe

`render.c` grew a temporary counter behind `SNX_ARCEUS_SNAP_DATA=1`, log only. At each draw it summed `cb_range` over the
constant-buffer slots each used stage's `si.cbuf_mask` names, which is the bytes the draw binds from guest memory. It
logged one `snap-data:` line each 600 presents, then was reverted with `git checkout`. The source was rebuilt clean
afterwards and `ctest` passed 294 of 294 (5 skipped).

The run is the village save and the usual script, 50 s, `--nvn_measure=1`. `faults=0`, `dropped=0`, `missing=0`,
`shown=1`, `frames=2201`.

## The table

Steady village, 600 presents a window:

| window | draws a frame | const bytes a draw | const bytes a draw, max | const bytes a frame |
| --- | --- | --- | --- | --- |
| load | 1072.6 | 9435.6 | 68864 | 10.1 MB |
| steady village | 1896.1 | 8870.2 | 68864 | 16.8 MB |

The steady window was `gpu_ms` 17.8 and `frame_ms` 21.3, inside the run-to-run drift of the earlier 21 to 23 ms band.

## Reading

The slice-1 snapshot is 2361 bytes because it copies the registers and the constant-buffer bind table, not the data they
name. The bound constant data is about 8.9 KB a draw on average, up to 69 KB, 16.8 MB a frame. Copying it into the
snapshot would be four times the 4 KiB the plan allows, so the worker must not copy it. It reads the guest bytes, and
the replay must not overwrite a pending draw's range before the worker reads it.

The engine already orders this for its own deferred draw. `r3d_pending_flush` renders the held draw before a constant
data write (`engines.c`, in `method_acts`), before a method that acts, and before a macro call, because the held draw
reads the constants as they were. The worker's hand-off uses the same points. It dispatches a draw when the draw op is
queued and waits at the deferred-flush points, so the worker reads the constant data before the replay writes the next
draw's. The snapshot stays 2361 bytes. The overlap is the register binds between a draw op and the next flush point.

That conservative wait bounds the run-ahead to the binds between a draw and the next constant upload, which is most of
the per-draw front end but not more. Whether the game reuses a constant range across consecutive draws decides if the
wait can be narrowed to actual overlaps. The bound ranges here are large (8.9 KB), so a range reused inside a frame
would have to be overwritten within the same stalls that the current deferred draw already waits for. That is an
implementation question for the worker, not a change to the snapshot.

## The decision

Go stays. The register snapshot is 2361 bytes, under 4 KiB. The constant data is not copied, it is read in the guest
memory under the replay's order at the existing deferred-flush points. The next step is the worker itself: dispatch at
the draw op, wait at the deferred-flush points, run `render_draw` on the worker from a shadow channel of the draw's
registers and binds, behind a setting whose default is the current path.
