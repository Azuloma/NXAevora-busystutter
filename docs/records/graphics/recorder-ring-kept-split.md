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

## 3.3b, the coupling found in the code

The staging path was read against the safety table before the worker was written. The table calls the staging helpers
leaf caches under a lock or a per-producer partition. Two couplings make the partition the first unit, not the move of
the staging itself.

**The writable outputs are one GPU-thread list.** `buf_copy_writable` (`buffer.c:2247`) appends each result to the
file-static `g_prep` and `g_prep_tail` (`buffer.c:267`) and indexes it with `walk_add` (`buffer.c:489`).
`vk_buf_writable_commit` (`buffer.c:409`) moves that list into `g_out`, and `vk_buf_writable_abort` (`buffer.c:391`)
frees it at the draw's retry (`render.c:3342`). A worker that stages a transform feedback range or a composed vertex
range would append to and free the GPU thread's list, and the GPU thread's next commit or retry would take the
worker's results with it. The list and its walk index must be per producer before any staging leaves the GPU thread.

**The staging ring position is the slot's, not the producer's.** `vk_stage` and `vk_stage_output` (`cmd.c:479`,
`cmd.c:474`) allocate through `stage_alloc` (`cmd.c:460`), which calls `vk_cmd()` (`cmd.c:464`) and takes the slot's
`stage` and `output` ring (`cmd.c:466`). `vk_frame_slot()` is thread-local (`cmd.c:719`), so a worker can bind a slot,
but two producers on one slot share one ring cursor, and the slot flushes the allocations at submit (`cmd.c:515`).
The ring needs a per-producer position before the worker can allocate.

`vk_buf_copy_writable` also records commands. A composed result is copied into the staged bytes through
`gfx_overlay` (`buffer.c:1348`), whose `copy_end` records on `vk_cmd()` (`buffer.c:1156`), so on a worker those copies
land on the worker's ring and must be merged ahead of the pass. That is the two-ring merge 3.2 built, reused as
planned. The guest reads, the pending-result compose and the `perf_bind` and `vk_temporal_feedback` side effects in
the staging loop (`render.c:3832`) stay ordered by the existing deferred-flush points.

The revised sub-steps:

- 3.3b-a, the producer partition. Give `g_prep` and `g_out`, their commit and abort, and the staging ring a per-producer
  position, with the serial path as the only producer. Default off, identity check. No measured win; it is the
  prerequisite that 3.3b-b cannot skip.
- 3.3b-b, the transform feedback staging on the worker. Post it at the draw's start and wait only before the XFB bind,
  so the worker stages while the GPU thread does the vertex, index and descriptor work. The 3.2 cycle needed the
  worker to hold `vk_lock` and run the pass; this worker runs neither, and its copies merge ahead of the pass.
- 3.3b-c, the vertex and index staging.
- 3.3c, the descriptor gathering, as designed.

3.3b-a is the first unit of the next session, because 3.3b-b without it races the writable list.

## 3.3b-a, built

The writable results and the staging ring now have a per-producer position, and the serial path is the only producer. A
`BufProd` in `gpu/vk/buffer.c` holds a producer's prepared list (`prep`, `prep_tail`) and its walk index (its buckets,
its free list and its lost flag; the per-result order stays one atomic count so a commit keeps the order they were
made). `vk_producer()` (`gpu/vk/cmd.c`, thread-local like `vk_frame_slot`) is 0 on the GPU thread and 1 only on a thread
that binds it. `vk_buf_copy_writable`'s repeated-binding scan and `prep_add` use the calling producer's list, and the
walk readers (`walk_index`, `src_index`, `land_composed_on`, `out_rebase_later`) visit every producer's index and
prepared list.

`g_out` stays one list on purpose. It is the frame's ordered committed output list, read and mutated by the landings,
`gfx_gpu_src` and the frame probes under `vk_lock`. `vk_buf_writable_commit` is the one point that adopts a prepared
list into it, and the GPU thread calls it after the worker's stage for the draw is done (3.3b-b waits before the XFB
bind, which precedes the commit). A per-producer `g_out` would make every one of those readers scan two lists or take a
lock for no gain. `vk_buf_writable_abort` frees every producer's prepared list; the worker's stage for the draw about to
start has not been posted yet and the previous draw's is already committed.

The staging ring is the output ring (`vk_stage`, `vk_stage_output`), so `Frame.output` is one `Ring` per producer. Each
has its own cursor, its own buffer and its own dead list, and `submit` and `vk_replay_submit` flush every one that was
used. `frame_recycle` resets them all. The upload ring (`f->stage`, `vk_stage_upload`) and the readback ring
(`f->back`) stay one: the prep worker stages neither.

Identity, four interleaved 60 s village runs (off, on, on, off): frames 2634 off, 2731 and 2703 on, 2745 off; steady
`gpu_ms` 18.427 and 18.352 off, 18.110 and 17.562 then 18.185 and 17.984 on, 17.757 and 17.583 off; `frame_ms` medians
22.031 and 22.060 off, 21.701 and 21.462 then 21.905 and 21.809 on, 21.521 and 21.429 off. The first off run is the high
outlier again (22.372 ms), the second off run and both on runs agree within 0.3 ms. 1892 to 1895 draws a window,
`faults=0`, `dropped=0`, `missing=0`, `shown=1` in every stats line. PPM MAD on-against-off 0.09 to 0.88, against 0.91
between the two off runs and 0.14 between the two on runs, so the picture is inside the run drift. Two confirming runs
on the deployed relink, off then on, gave 2733 and 2740 frames, `frame_ms` medians 21.889 and 21.331 then 21.509 and
21.487, PPM MAD 0.15, and the same clean counters. `ctest` 294/294 (5 skipped); `vulkan_compare.py` and
`vulkan_inplace.py` now build the producer table around the extracted `buffer.c` code. No frame win is expected or
claimed: this is the structure 3.3b-b needs.

## 3.3b-b, built

The plain transform feedback staging now runs on the prep worker. A worker thread (`gpu/vk/draw_prep.c`) runs one job
the GPU thread posts per draw. The GPU thread posts it at the draw's start, right after the shaders are resolved, and
waits for it before the transform feedback bind, so the staging overlaps the vertex, index and descriptor work.

The design expected the worker's staging commands to merge ahead of the pass on the two-ring recorder. The code says
that the staging's commands are not the cost. The camera's 600 present line (`perf-writable`) puts the whole writable
staging at about 1.26 ms a frame: setup 0.05, the result block's allocation 0.48, the original bytes 0.03, the page map
0.08, the staging 0.04, the copy 0.03, the overlay 0.03 and the tail 0.53 (`gfx_out_new` and `prep_add`). The commands
are the composed overlay, which copies a pending result's GPU bytes into the staging. They cost 0.03 ms a frame and
stay on the GPU thread. So this slice moves the host work only, and the worker records no command. There is no second
ring, no sequence wait and no merge, which is also the class 3.2 deadlocked in.

A range takes the worker when the GPU thread finds, at the draw's start, that `g_renderer->mem_pending` answers no for
it (no graphics, compute or image result over its pages) and `range_owned` says no. Such a range is the plain path of
`buf_copy_writable`, so the worker can take it without the result walk, the ownership landing or a command. A composed
range or an owned one stays on the GPU thread. The GPU thread keeps the decision, the staging allocation
(`vk_stage_output_prod(1, ...)`, so the ring's cursor and dead list stay its own), the whole-capture preload, the side
effects (`wmark_set`, `out_wrote`, `copy_note`, `cap_note`) and the bind. The worker makes the result (`gfx_out_new`,
`out_map`, the guest bytes), copies them into the staging and appends the result to producer 1's prepared list and
walk index, which the commit adopts at the draw's end.

The safety edges. The GPU thread holds `vk_lock` for the whole recording, so no landing can run while the worker stages.
The worker never takes `vk_lock` and calls nothing that could: `read_worker` is `read_untracked` without the
`own_acquire` landing, whose page-aligned range could reach an owned page beside the range and wait on the producer
lock the GPU thread holds. The prep list and the walk index are producer 1's, and the walk entry is published with a
release store that the readers load with acquire (`walk_ref`, `src_index`, `walk_index`, `land_composed_on`). The GPU
thread is drained at a posted job's own bind, at `vk_buf_writable_abort` (render.c and renderer.c) and at
`frame_recycle`, so the worker never writes into a list or a ring that is being freed or reset. The job array is
file-static because a job outlives an abandoned draw, and `vk_prep_post` waits for the previous job before it reuses it.
Composed and owned ranges, the perf builds (`SNX_ARCEUS_PERF_TIMES`, the probes) and `nvn_draw_split`'s shadow stay on
their existing paths.

Measured in Jubilife Village, the same save and script as 3.3b-a, 60 s a run, off and on interleaved. Off gave 2688,
2696 and 2687 frames (a fourth, the first run out of an idle machine, is the usual high outlier at 2440). On gave 2754
and 2735 frames, and one run out of an idle machine came in at 2596. The steady `gpu_ms`: off 18.018, 18.180 and
18.189, on 17.416 and 17.837. The `frame_ms` medians: off 21.787, 21.986 and 22.002, on 21.260 and 21.568. So about
1.8 to 2.4 percent more frames, 0.35 to 0.63 ms less on the GPU thread and 0.42 to 0.74 ms off the median. Every run
had `faults=0`, `dropped=0`, `missing=0`, `shown=1` and 1887 to 1908 draws a window, and the off and on draw counts
agree.

The picture. An end shot differs by 2.17 and 2.26 mean absolute between off and on, which is more than 0.13 between two
off runs, but the on runs differ by 1.15 from each other at the same wall time and by 1.49 at the same present count
and the same 40 FPS limit, against 1.58 between off and on there. The difference is inside the run-to-run animation
drift, as two 40 FPS limited runs of the same setting show, but a shot is still worth the user's look.

The CPU busy time, sampled over 26 to 44 s of one 48 s pair with `Get-Process`: 2.567 cores off against 2.726 on
(+0.16). That on run was also 0.34 ms slower, so the pair is inside its own drift and does not separate the worker's
wake costs from the frame. The worker spins 2000 pauses for a job before it sleeps, and the post wakes it only when it
sleeps.

The exit is not met: the frame is about 21.4 ms against the 21.1 ms and the run about 45.7 FPS against the 47. So the
setting stays at 0, `nvn_xfb_worker`, and the default path is unchanged. The slice is kept because it moves the frame
inside the noise and because 3.3b-c, the vertex and index staging, reuses the thread, the job slot and the drains. The
next lever is 3.3b-c, or a decision to close the structural lever and report the plateau.

## 3.3b-c and 3.3c, closed

The 3.3b plan expected the vertex, index and descriptor staging to follow the transform feedback staging onto the same
worker. The code does not allow that without a new buffer cache, so the two sub-steps are closed.

The vertex and index lookups are `vk_buf_get_input`, which is `buf_get` (`buffer.c:3024`). It is not a guest read. It
owns the global buffer cache (`g_vbi`, `g_vb`, `g_own`), the GPU thread mutates it under `vk_lock`, and its paths record
GPU commands:

- an own-buffer read (`buf_get_owned`, `buffer.c:2897`) ends the pass with `vk_render_end()` and fills the staging
  through `vk_guest_read` (`buffer.c:2911`, `2915`), which asks `gmem_need` and records `rec_CmdCopyBuffer` and a read
  barrier (`owned.c:279`).
- a new own buffer (`make_own_`, `buffer.c:2799`) also ends the pass and records a copy and two barriers
  (`buffer.c:2817` to `2822`).
- `range_owned` (`buffer.c:2875`) states it needs `vk_lock` held, as `own_hash` does.

`render_draw`, where the vertex and index staging runs, is called under `vk_lock` (`vkr_draw`, `renderer.c:179` to
`191`). A worker at `buf_get` would need the same lock the GPU thread holds while it waits for the worker's job, which
is the cycle slice 3.2 deadlocked in (`recorder-ring-worker.md`). A worker that skipped the lock would race the cache
arrays, the staging ring and the own list the GPU thread mutates in the same draw.

Moving only the guest read and the copy does not separate the cost either. The own buffer is what makes repeated vertex
lookups cheap: an unchanged stream is read from own device memory, and making or patching that buffer is a recorded GPU
copy. A worker cache with no own buffers would stage every stream every draw, which the busy-time analysis already
measured as the opposite of the win (`busy-time-analysis.md`, "The vertex re-stage is the used bytes, not the window's
tail" and "The host memcpy is the vertex streams' staging"). The safe move needs a per-producer buffer cache whose
own-buffer writes are recorded on the recorder thread and merged ahead of the pass, which is the two-ring design again
and a new subsystem, not the reuse of the 3.3b thread the plan assumed. The descriptor staging (3.3c) shares the same
dependency through `buf_get`'s constant-buffer lookups.

Decision: close 3.3b-c and 3.3c. The 3.3b worker (`nvn_xfb_worker`) stays default off. The steady plateau is the replay
path's structural cost, and passing it needs the buffer cache and its own-buffer copies to leave `vk_lock` first, which
is a larger design for the user to choose.

The plateau, measured. The serial steady village on this tree is 2643 frames in 60 s with `gpu_ms` 17.885/18.295 and
`frame_ms` medians 21.265/21.319 (`sq_off.out`), about 44 to 45 FPS. C1a's direct report write moved the frame 1.6 to
2 ms, C2a's report batch 0.45 ms, and the 3.3b-b worker 0.42 to 0.74 ms of the median when it is on (default off). The
load stutter is the game's own streaming and is closed in `docs/records/analysis/stutter-analysis.md`.

## The buffer lookup, sized

3.3b-c and 3.3c were closed because a per-producer buffer cache is a new subsystem. The next step was to size what it
would move. A temporary probe (not committed) timed every `buf_get` call on the steady village and sorted it by the
path it took, with the staged path's guest read, hash and copy apart and the own-buffer commands (owned read,
`make_own`, patch) apart. It ran with `SNX_ARCEUS_BUF_PROBE=1` and no timing line, so the heavy PERF-22 and PERF-23
instrumentation was off. The probe reads a clock at the entry and at the return of every call, and the frame pays for
it. Two 90 s runs of the same village script, probe off and on, gave `frame_ms` medians 21.572 to 21.669 against
22.892 to 23.303 and `gpu_ms` 17.766 to 17.884 against 19.186 to 19.599, so about 1.4 to 1.7 ms a frame. That is 76 ns
a clock read over the 18,412 reads of the 9,206 calls, and each class has one read (its return) taken off its measured
time before the classes are compared.

The steady village, a frame, with the probe's read taken off. The pending path, a result bound in place or composed,
is 0.44 ms in 1,210 calls. The own path is 1.62 ms: own_same 1.48 in 1,904 calls (its own buffer re-hashed and kept),
own_made 0.10 in 31, patch 0.04 in 25, owned_read 0. The staged path is 0.86 ms. The fast hits (3,550 own and 789
staged calls) are near zero, the measured 0.27 and 0.05 ms are the probe's clock read. Across the 3,631 slow paths
the guest read is 0.25 ms, the hash 0.91 ms and the memcpy 0.12 ms. The own-buffer commands the paths record (the
copies and barriers of the owned read, `make_own` and the two patches) are 0.13 ms together, a subset of the classes
above. The bytes agree with `perf-own` on the same tree with the timing line on: 15.19 MB of own buffers and 3.81 MB
staged a frame, 19.0 MB hashed.

So the lookup loop is about 2.9 ms of work a frame on this tree, 1.6 ms in the own path and 0.9 in the staged path,
with 0.44 in the pending path. The earlier 3.73 to 3.90 ms figure was the same loop on the older 38 FPS tree. The
commands the own path records are only 0.13 ms, so the cost is the hashing and the checks, not the recording. A
per-producer buffer cache whose own-buffer writes merge ahead of the pass could run the own and staged paths on a
worker, because neither would then touch the GPU thread's cache or its commands. The pending path reads the result
tables the release thread mutates, so it may stay serial. If the 2.5 ms of the own and staged paths overlapped, the
21.6 ms steady frame would be about 19.1 ms, past the 47 FPS exit. The overlap is not whole, since the worker still
waits at the draw's binding and the pass, but the own path alone is more than 3.3b-b's 0.42 to 0.74 ms of the median.

With the timing line on, the same probe measured 6.25 ms a frame. That is the timing line's own asks inside the slow
paths (`probe` and the step timers, about 1.5 ms) plus the probe, which is why the split above ran without it. The
probe is reverted and the tree is clean at `a9199c0c`. Run files are `bg2.*` (probe on), `bg3.*` (probe off) and
`bg1.*` (timing line on) in `C:\Users\Azunel\AppData\Local\Temp\opencode\busy\`.

The choice is the user's: build the per-producer buffer cache, a new subsystem of more than 300 lines, or close the
task at the plateau. Do not start it before the go-ahead.

## Files

`render.c` (the seam and `DrawPrep`), `renderer.c` (the post and the wait), a new `engine/src/nx/gpu/vk/draw_prep.c` or
the 3.2 `draw_worker.c` (the queue, the thread, the per-slot result), `record.c` (the worker ring and the merge),
`buffer.c` (the staging and lookup safety), `pipeline.c` only if the worker looks up, `cmd.c` (the per-slot staging
partition), `gpu.h` and `vk.h` (the job and result types), and `settings.txt` (`nvn_draw_split`).

## Licenses

NXAevora is GPL-3.0-or-later. The worker and the sequencer are our own code. The Zelda ports are read as architecture,
not ported. Atmosphere is GPL-2.0-only: read, never port.
