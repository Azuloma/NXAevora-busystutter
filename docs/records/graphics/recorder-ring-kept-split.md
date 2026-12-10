<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
<!-- Copyright 2026 the NXAevora contributors -->

# The kept and cache split, slice 3.3

Slice 3.2 of `recorder-ring-plan.md` moved the whole draw to a worker and deadlocked. The worker held `vk_lock` across
its draw, the GPU recorder's consumer waited for that draw, and a `vk_lock` holder on another thread waited on the
consumer's drain. The cycle is structural, not a bug to tune away (`recorder-ring-worker.md`).

This file designs slice 3.3. The GPU thread keeps the kept decision, the pass and the draw's command order. The worker
runs only the input-only preparation, never takes `vk_lock`, never runs the pass and never records the draw itself. It
is a design. No code is written until the first sub-step is approved in the task file.

## The seam to aim at

`prep-worker-split.md` measured the renderer call on the steady village at 12.5 to 13.4 ms of the 21.3 ms frame, and
the input-only part at 8.2 to 8.9 ms, about two thirds. The components named there are the vertex lookups (3.7 to
3.9 ms), the descriptor sets (3.1), the pipeline and shader keys (1.9) and the transform feedback staging (3.1), on the
older 18.3 ms tree. The latest 600 present window has 1893 draws a frame, 54.5 percent kept, 981k descriptor sets written
and 1.29M reused.

The exit is the workstream's: the frame under about 21.1 ms median and over about 47 FPS, `faults=0`, `dropped=0`,
`missing=0`, `shown=1`, draw counts inside the run noise, and the PPM mean absolute difference near zero. A sub-step
that does not move the frame is reverted to the last good commit and recorded.

## What the worker must never do

- Take `vk_lock`. That was 3.2's cycle.
- Run the pass or touch `g_rp`, `render_begin` or `render_end`.
- Write `g_draw`, `g_dyn` or any kept state.
- Record the draw's bind and draw commands.
- Submit a frame slot or wait on the recorder's drain.

## The split

The GPU thread, in op order, keeps:

- the shadow gather and the whole kept decision: `draw_kept`, `draw_shaders`, `fs_key`, `fs_variant`, `target_formats`,
  `draw_key`, `vertex_regs_keep`
- `read_targets`, the AO, foliage, volumetric fog and temporal before hooks
- `render_begin` and `render_end`, and the `g_rp` pass
- the pipeline handle and the recorded command order of the draw

The worker, per draw, with no `vk_lock`, does:

- `cb_prefetch` for the vertex and fragment constant buffers
- the vertex binding lookup and staging: `vk_buf_prefetch`, `vk_buf_get_input`, `copy_restrided`
- `draw_storage_read` and `vk_buf_draw_prepare`
- the descriptor write gathering and hashing of `stage_set_` for the vertex, fragment and between stages, up to the
  `DescWrites` and the two 64-bit hashes
- the index staging: quads, 8-bit widening, the restart index and the plain lookup
- the transform feedback staging: `vk_buf_copy_writable` and `vk_buf_copy_writable_whole`
- the input snapshot it reads: the stage 1 shadow already copies `r3d`, `cbind`, `cbind_size`, the inline indices,
  `render_pred` and the transform feedback counters, which is the input-only set of `prep-worker-split.md`

The worker returns a `DrawPrep` by value into a per-slot result: the descriptor write lists and hashes, the vertex,
index and transform feedback buffer handles with their offsets and sizes, the index type and count, and a retry flag.
It does not call `vk_rec_new_set` and it does not record a bind or a draw.

## Why this breaks the 3.2 cycle

The worker's ring carries only staging copies and descriptor writes, and those must be applied before the frame's pass
opens. It carries no draw and no pass command. The wait for a prep is made by the recorder thread, which holds no
`vk_lock`, not by the GPU thread. The worker takes only leaf cache locks and never holds one while it waits for the
GPU thread. A `vk_lock` holder on another thread may still wait on the recorder's drain, and the drain may wait on the
worker, but the worker needs no `vk_lock` and no pass state, so it can always finish. That is the edge 3.2 did not
have, because its worker's draw needed the lock and the pass.

## The ordering, and why record-and-wait cannot win

The recorder is asynchronous. The GPU thread is a producer that queues packets and the recorder thread applies them,
so "the GPU thread records the draw" really means "the GPU thread queues the draw's packets". Queuing draw N with the
staging of prep N still needs prep N's handles, so the producer would wait at draw N and no work would overlap. The
producer's window between two draws is only about 4 us (`prep-worker-window.md`), and it cannot queue draw N+1 before
draw N without going out of order.

Overlap therefore needs one of two shapes.

- The worker applies the draw itself on its ring. This is 3.2 and it deadlocks, because applying a draw needs
  `vk_lock` and the pass state.
- The GPU thread queues a draw packet parameterised by prep N, and the recorder thread resolves prep N when it applies
  that packet. The worker has prep N ready by then, or the recorder thread waits for it. The producer never waits for
  a prep and runs on through the op walk.

This slice takes the second shape. The two-ring merge of 3.2 is reused, with the GPU recorder's thread as the only
applier of both rings into the slot's one command buffer, so two threads never record into one command buffer. The
worker's ring has no applier thread of its own.

The merge orders the worker's staging up to sequence S before the first GPU packet that carries S, which places the
staging and the descriptor writes before the draw's `render_begin`, where they belong. The draw packet itself waits for
prep S. On the sequence's signed difference the same rule as slice 3.1 holds.

## The draw's binding state

`g_dyn` records what the command buffer already bound, and it is read and written by `render_draw`, by
`vk_render_forget_state` (ao, foliage, postfx, imgui, `record.c`'s frame recycle) and by the clear path. A draw packet
that the recorder thread applies no longer lets the GPU thread own `g_dyn` for that draw. The binding decision moves
with the draw. The recorder thread becomes the single writer of `g_dyn` for the draw's pipeline, sets, offsets,
vertex and index bindings, viewport and scissor, and `vk_render_forget_state` becomes a packet queued at the same
place the direct call is made today, so the producer and the applier cannot disagree about what is bound.

The pipeline and the dynamic state are known from the decision, so their elision can stay on the producer if the
producer keeps its own copy. The set and buffer elision compares handles that only prep N has, so it belongs to the
applier. The first worker sub-step may bind the sets and buffers every draw and let the elision return in a later
sub-step, because the bind is a cheap queue push and the gathering is what moves.

## Cache and shared-state safety

| Item | Owner after the split |
| --- | --- |
| `g_draw`, the kept state | GPU thread only, passed into the job, never read by the worker |
| `g_rp`, `render_begin`, `render_end` | GPU thread and the recorder thread's pass packets only |
| `g_dyn` | the recorder thread for draws, with `vk_render_forget_state` as a packet |
| `buffer.c` `buf_get`, `vk_buf_get_input`, `copy_restrided`, `vk_buf_prefetch` | the worker, under a cache lock or a per-producer partition, and never while a `vk_lock` holder waits on the merge |
| `vk_stage` | per frame slot today (`g_fr[vk_frame_slot()]`). The worker binds a slot and gets its own position in that slot, not the GPU thread's |
| `pipeline.c` `vk_pipeline_get_deferred` | GPU thread only in the first sub-step, from the decision's key. The cache already has `g_pj_lock` and per-entry locks if the worker later looks up |
| `desc_set_cached` | the worker computes the hashes and the write list. The recorder thread inserts and calls `vk_rec_new_set`, or the table is partitioned per producer |
| `vk_rec_new_set` | the recorder thread, so the set and its bind are on one ring and one thread |
| `g_scene_shift`, `g_spatial`, `g_pg_draw`, `g_pg_textures`, `g_vk_scale`, the temporal state | passed by value in the job, or a read-only snapshot. The worker never writes them |
| `gmem_ptr`, `gmem_read` | the worker reads guest memory. A read that has to land and submit returns the retry flag instead |

The retry flag matters. `render_draw` already retries when a guest read during the preparation submitted and landed an
older output into the bytes the descriptors were read from (`setup_frame != vk_submit_number()`, `render.c`). The job
carries the submit number. A prep that sees it move returns the retry flag, the producer re-posts the whole draw, and
no partial prep is applied.

The guest-write ordering is unchanged from slice 1.5 and 1.6. The producer posts a draw after any slice submit and just
before the job is visible, the worker reads the guest bytes against the existing deferred-flush points
(`r3d_pending_flush`), and the GPU thread drains posted jobs before a flush and before `vk_rec_sync`.

## Sub-steps and their exits

- 3.3a, the decision record. The GPU thread computes the decision and calls a serial `render_draw` that reads it instead
  of `g_draw`. The worker does nothing and the recorder path is unchanged. Exit: the draws and the picture are the same,
  `faults=0`, the PPM MAD inside the run drift, `ctest`. This proves the decision is complete before a thread exists,
  the same shape as slice 3.1 for the sequencer.
- 3.3b, the worker on the staging. Post the shadow and the decision, move the vertex, index and transform feedback
  staging to the worker, and resolve their handles on the recorder thread. Exit: the frame below the plateau, or revert
  and record.
- 3.3c, the worker on the descriptor gathering. Move `stage_set_`'s write gathering and hashing, keep `vk_rec_new_set`
  on the recorder thread. Exit as above.
- Settings: `nvn_rec_sequence` with a new `nvn_draw_split` (default 0). The shadow is the `nvn_draw_worker` gather. The
  default path stays the serial one.
- Never retry: the wait-worker, unit 50, a worker that holds `vk_lock`, or a worker that runs the pass.

## Risks and rollback

The first risk is the picture. A missing decision field draws a wrong pipeline, buffer or descriptor. The guards are
`faults=0`, the draw counts, the PPM check and the user's look at a shot, because this model cannot read images. The
second risk is a race in a cache or the binding state. Each row above has one owner or one lock, so a race is a
correctness bug to fix, not a timing tweak. The third risk is that the recorder thread's prep wait serialises it on the
worst draw. The run-ahead window and the 16-slot queue of 3.2 set the depth.

Every sub-step is behind a default-off setting, so a failed step is one revert to `e2d8bb09`.

## 3.3a, built

New setting `nvn_draw_split` (default 0). The kept state is now the by-value `DrawKeep` struct, and `render_draw` reads
it through a pointer instead of the file-global `g_draw`; `draw_kept`, `vertex_regs_hold` and `vertex_regs_keep` take
it too. When the setting is on, `vk_render_draw` copies the live state into a local `DrawKeep job`, renders the draw
from that copy, and commits it back. That copy is the self-contained decision a later slice posts to the worker. When
the setting is off the serial draw passes the live state, so the shipped path is the same code over the same struct.

Four interleaved 60 s village runs, off then on twice then off: frames 2558 and 2724 off, 2699 and 2750 on; steady
`gpu_ms` 19.496 and 18.184 against 17.944 and 17.983 off, 17.959 and 17.826 against 17.637 and 17.671 on; `frame_ms`
medians 22.568 and 22.062 against 21.691 and 21.804 off, 21.624 and 21.585 against 21.391 and 21.533 on; 1886 to 1897
draws a window; `faults=0`, `dropped=0`, `missing=0`, `shown=1` in every run. `PPM` MAD on against off is 1.36 and 0.74,
inside the drift of 1.32 between the two off runs and 0.78 between the two on runs. The first off run is the outlier on
the high side, the second off run and both on runs agree within 0.3 ms. `ctest` 294/294 (5 skipped). The decision is
complete by value, so 3.3b can post this struct with the shadow and the worker needs no global.

## Files

`render.c` (the seam and `DrawPrep`), `renderer.c` (the post and the wait), a new `engine/src/nx/gpu/vk/draw_prep.c` or
the 3.2 `draw_worker.c` (the queue, the thread, the per-slot result), `record.c` (the worker ring and the merge),
`buffer.c` (the staging and lookup safety), `pipeline.c` only if the worker looks up, `cmd.c` (the per-slot staging
partition), `gpu.h` and `vk.h` (the job and result types), and `settings.txt` (`nvn_draw_split`).

## Licenses

NXAevora is GPL-3.0-or-later. The worker and the sequencer are our own code. The Zelda ports are read as architecture,
not ported. Atmosphere is GPL-2.0-only: read, never port.
