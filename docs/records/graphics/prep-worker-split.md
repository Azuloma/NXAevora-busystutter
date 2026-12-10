<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
<!-- Copyright 2026 the NXAevora contributors -->

# The prep-worker split, slice 1

The sizing probe of `prep-worker-plan.md`, "The first slice, and the exit". A temporary read-only probe split the
renderer call on the steady village into the preparation that reads only the draw's inputs and the rest, then copied
a candidate input snapshot each draw to measure its bytes and its cost. The probe was reverted. This file records the
method, the table and the go/no-go.

## The probe

`render.c` grew a temporary wrapper and a probe behind `SNX_ARCEUS_PREP_PROBE=1`, log only. The wrapper timed the whole
`render_draw` and counted its calls. Inside `render_draw` it timed these calls as the input-only part:

- `draw_shaders`, `fs_key` and `fs_variant` (the shader variant selection)
- `cb_prefetch` and `draw_indices_prefetch`, `draw_storage_read`
- `target_formats` and `draw_key` (the pipeline key)
- the vertex binding block: `draw_last_vertex`, the two prefetch passes, `vk_buf_get_input` and `copy_restrided`
- the three `stage_set` calls (the descriptor sets)
- the index staging (quads, 8-bit widening, the restart index and the plain lookup)
- the transform feedback buffer staging (`vk_buf_copy_writable`, `vk_buf_copy_writable_whole`)
- `vk_pipeline_get_deferred` (the pipeline lookup)

The shared part is everything else: `draw_kept`, `read_targets`, the AO, foliage, volumetric fog and temporal hooks,
`render_begin` and `render_end`, the `g_dyn` bookkeeping, every recorder command, the viewport, scissor and state
words, the temporal object passes and the census. The probe wrote one `prep-probe:` line each 600 presents.

The snapshot probe copied a candidate input set into a static 16 KiB scratch and summed its bytes. The set is the
full bound constant-buffer table (`cbind[5][18]` and `cbind_size[5][18]`, 1080 bytes), the registers the draw path
names, the viewports and scissors the draw uses, the color targets `RT_CONTROL` names, the used vertex attributes and
streams and limits, the blend slots of the used targets, the transform feedback controls and layouts when they are on,
the shader program slots, and the draw's own arguments and the instance count.

The source was rebuilt, the two runs made, and the probe reverted with `git checkout`. The clean source was rebuilt
afterwards (exe `CE103B19...`, a build of the `73434f4f` tree) and `ctest` was 294/294 (5 skipped).

The runs are the village save and the script of the last units, 60 s each, with
`--script="7000:1,7300:0,11000:1,11300:0,15000:1,15300:0,19000:1,19300:0"`. The steady windows are the last two of
each run. Every run had `faults=0`, `dropped=0`, `missing=0` and `shown=1`.

## The table

Steady village, 600 presents a window, per draw and per frame:

| window | draws a frame | total us | input us | shared us | input ms | shared ms | input share |
| --- | --- | --- | --- | --- | --- | --- | --- |
| run 1, window 3 | 1894.8 | 6.973 | 4.684 | 2.289 | 8.876 | 4.337 | 67.2% |
| run 1, window 4 | 1892.3 | 7.056 | 4.712 | 2.344 | 8.917 | 4.435 | 66.8% |
| run 2, window 3 | 1893.3 | 6.684 | 4.419 | 2.265 | 8.367 | 4.288 | 66.1% |
| run 2, window 4 | 1893.3 | 6.596 | 4.356 | 2.240 | 8.247 | 4.241 | 66.0% |

The candidate snapshot and its copy, the same windows:

| window | snapshot bytes a draw | bytes a frame | copy us a draw | copy ms a frame |
| --- | --- | --- | --- | --- |
| run 1, window 3 | 2361.0 | 4.47 MB | 0.046 | 0.087 |
| run 1, window 4 | 2361.2 | 4.47 MB | 0.047 | 0.089 |
| run 2, window 3 | 2361.1 | 4.47 MB | 0.046 | 0.087 |
| run 2, window 4 | 2361.1 | 4.47 MB | 0.046 | 0.087 |

The load windows before the steady village were left out. They carry 16.6 thousand draws at 13.3 to 13.6 us a draw,
which is the area load and not the steady frame.

The steady frame rate was 44.1 to 44.5 FPS in run 1 and 45.3 to 45.8 FPS in run 2, at the older quiet build's band
(about 44.3 to 44.6). The probe's cost is inside the run-to-run drift. The draw path is about 12.5 to 13.4 ms of the
frame, down from C2's 18.3 ms, which is the C1a and C2a wins on this tree.

## Reading

The draw path's input-only part is 8.2 to 8.9 ms a frame, about 66 percent of the 12.5 to 13.4 ms renderer call. That
is well over half, so the preparation is not dominated by the kept-draw state and the pass. `draw_shaders` and
`draw_key` run only on the draws that do not keep the previous state, and the vertex lookups, the descriptor sets and
the transform feedback staging are the largest parts in every window, which agrees with the earlier split
(`busy-time-analysis.md`, "The draw path's vertex lookups, split": lookups 3.7 to 3.9 ms, sets 3.1, keys 1.9, xfb
3.1).

The candidate snapshot is 2361 bytes a draw, under the 4 KiB exit, and its copy is 0.046 us a draw, 0.09 ms a frame.
The 1080 bytes of bound constant buffers are a little under half of it, and the registers the draw names are the
rest. The copy is cheap enough that a worker path can afford it per draw.

Two caveats. The input-only timers include the shader and pipeline-key work that reads resolved shader handles and
target surfaces, which a worker would receive from the GPU thread rather than find in the raw register snapshot. The
measured bytes therefore size the register and constant input, not the handles. The measured copy is a gather of
many small ranges, and a compact layout could make it cheaper still.

## The decision

Go. The input-only part is about two thirds of the renderer call, over the half the plan requires, and the snapshot
is 2361 bytes a draw, under the 4 KiB the plan requires. The next step is the user's decision to write the worker, as
`prep-worker-plan.md` asks before the first worker code. On that go, slice 2 is the snapshot type in
`gpu/vk/vk.h`, the worker queue and thread, the hand-off in `renderer.c` and `render.c` behind a setting whose default
is the current path, and the fallback to `render_draw` for any draw the worker cannot prepare.
