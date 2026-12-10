<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
<!-- Copyright 2026 the NXAevora contributors -->

# The prep worker's shadow channel, stage 1

Slice 1.6 decided the worker runs ahead and waits only on a real constant-range overlap. Before the worker thread is
built, this stage makes the inputs it renders from a copy of the channel and renders from that copy on the GPU thread.
It is the first half of slice 2 of `prep-worker-plan.md`: it proves that `render_draw` from a snapshot draws the same
picture as from the live channel, with no concurrency, so a later stage can move the same call to a worker without a
second unknown. Recorded here; the worker thread is the next unit.

## What changed

- New setting `nvn_draw_worker` (section Debug, startup, default 0). At 1, `vkr_draw` (`gpu/vk/renderer.c`) calls
  `vk_draw_shadow_gather` (`gpu/vk/render.c`) and renders the returned shadow channel. At 0 the draw reads the live
  channel as before.
- The gather copies the fields `render_draw` and its helpers read: `id`, the whole `r3d` register file, `r3d_dirty`,
  `cbind`, `cbind_size`, `render_pred`, `render_off`, `xfb_started`, `xfb_reload`, `instance_count`, and the inline
  indices. It clears the live `r3d_dirty` as `render_draw` does. The inline indices of a draw are copied into a growable
  buffer, because the producer may reuse the channel's buffer before a worker would read it; a copy that fails returns
  NULL and the draw falls back to the live channel.
- `vk_draw_shadow_commit` writes the two counters a draw changes (`xfb_started`, `xfb_reload`) back to the live channel.
  Those are the only writes `render_draw` makes to its channel.

The register file is copied whole rather than gathered word by word: it is 16 KiB, about 0.3 us a draw at the
measured copy rate, well inside a draw's 4 us producer window (`prep-worker-window.md`). Narrowing it to the ~320
named words of slice 1 is a later option if the copy shows in the frame.

## The runs

The exe is a clean build of this tree (sha `4F2FCBD2...`, and `D097D7FD...` after the `r3d_dirty` clear moved to the end
of the gather so a failed inline copy leaves the live channel's bits for the fallback), `ctest` 294/294 (5 skipped). The
village save and the usual script, 45 s, `--nvn_measure=1 --shot=STEM --shot_every=600`.

| run | setting | frames | draws a frame (steady windows) |
| --- | --- | --- | --- |
| off | 0 | 2073 | 1894 to 1898 |
| off2 | 0 | 2103 | 1894 to 1898 |
| on | 1 | 2051 | 1889 to 1901 |
| on2 | 1 | 2075 | 1896 to 1899 |

Every run had `faults=0`, `dropped=0`, `missing=0`, `shown=1` and exit 0. The two off runs differ by 30 frames
(1.4 percent) on their own, so the on runs' 1 percent under off is inside the run-to-run drift and is the shadow copy's
cost. `off`, `off2` and `on` ran on `4F2FCBD2`, `on2` on `D097D7FD`.

## The picture

The mean absolute difference of the PPM shots (2560 x 1440), off against on and off against off:

| shots | off / on | off / off2 | off2 / on2 |
| --- | --- | --- | --- |
| final | 0.69 | 0.73 | 0.69 |
| present 1200 | 0.49 | 0.63 | 0.69 |
| present 1800 | 0.77 | 0.48 | 0.20 |

The on-against-off difference is inside the off-against-off drift, so the shadow render draws the same picture as the
live channel. This model cannot read an image; the PPM number and the draw counts are the check, and the user can look
at `dw_on.ppm` if a visual check is wanted.

## Decision

Stage 1 holds. The snapshot is a faithful copy of the draw inputs, the draw counts agree and the picture is unchanged
within the run-to-run noise. The next unit runs the same `vk_render_draw` on a worker thread from this shadow, dispatch
at `r3d_pending_flush`, wait on a real constant-range overlap in `r3d_const_flush`, before any non-draw renderer
callback, and at submit, present, reset, `mem_changed` and the syncwait, with the query and release order guarded as
unit 49 did. If the frame does not move, it is reverted and recorded as unit 50 was.
