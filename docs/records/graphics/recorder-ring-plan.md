<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
<!-- Copyright 2026 the NXAevora contributors -->

# A sequenced recorder ring for the prep worker

The prep worker's second thread (`prep-worker-thread.md`) lost because `vkr_draw` holds `vk_lock` across the whole
draw and the worker's draw is not hidden behind the producer's 4 us window. This file designs the change that would let
two recording producers run at once and put their commands back in the op order with a sequencer. It is a plan, not a
specification, and no code is written until the user approves the first slice.

It builds on `prep-worker-plan.md`, `prep-worker-split.md`, `prep-worker-const-data.md`, `prep-worker-window.md`,
`prep-worker-shadow.md`, `prep-worker-thread.md`, `parallel-replay-design.md` units 45 to 50 and
`busy-time-analysis.md`, "The structural lever, sized".

## What the tree already has

- Two recorders, `g_rec_gpu` and `g_rec_worker` (`record.c:39-60`). Each has its own ring, its own thread, its own
  publish and its own per-slot command buffers. `vk_rec_worker_bind` puts a calling thread on the worker's recorder
  (`record.c:127-130`). The queue calls of the two are serialized by `g_submit_m` (`record.c:216-217`), and
  `record.c:126` leaves their stream order to the next unit.
- The shadow channel (`render.c:3258-3305`) copies the inputs `render_draw` reads, 2361 bytes a draw, behind
  `nvn_draw_worker` (default 0). `vkr_draw` gathers the shadow, renders from it and commits the counters, all under one
  `vk_lock` (`renderer.c:174-191`).
- The per-draw state is not per producer. `g_dyn` is per frame slot (`render.c:2425-2427`) and `g_rp` is per slot
  (`render.c:44-46`), but `g_draw`, the kept pipeline and shader state, is one global (`render.c:2607`). A draw's
  commands therefore depend on the draw before it.

## The mechanism that lost

Stage 2 moved the whole `vk_render_draw` call to a worker and kept `vk_lock` across it. The producer could not decode
while the worker rendered, and the worker could not render while the producer pushed its 4 us of between-draw work, so
the two threads took turns and the per-draw time grew by the render's own length. Disabling the guest-write drain and
the start handshake recovered only about 3 FPS, so the waits were not the loss. The two candidates the numbers could
not separate were the scheduler not running the worker during the producer's short bursts, and the worker reading the
16 KiB shadow cold on its own core.

A sequencer addresses both. The worker is not scheduled inside the producer's window. It works continuously on its own
ring, and the producer runs ahead until the queue's back-pressure stops it. Each worker slot can carry its own warm
snapshot, so the shadow is not cold per draw. What the sequencer must add is the command order, because the whole-draw
worker emits the same packets the GPU thread emitted, only on another ring.

## What a sequencer must do

1. The GPU thread assigns each draw a sequence number before it decodes past it. It gathers the draw's inputs into a
   per-slot shadow and posts `{sequence, slot}` to the worker queue. It does not take `vk_lock` for the draw and it
   does not call `vk_render_draw` for it.
2. The worker runs the draw from the shadow and writes its packets into the worker's recorder ring (`t_rec` is
   `g_rec_worker`). Each packet carries the draw's sequence. The worker does not hold `vk_lock` across the draw. It
   takes the lock only for the short cache operations that need it.
3. One consumer applies both rings to the slot's one command buffer in sequence order. The GPU thread's ring carries
   the non-draw ops in op order and any draw it still keeps. The worker's ring carries the moved draws. The consumer
   waits only when the next packet's sequence is a moved draw that is not published yet. Because both rings feed one
   command buffer, the submission stays one stream and one command buffer per slot, not two chunks like unit 50.
4. The commands that are not order-free stay on the GPU thread's stream, or carry the sequence and are applied by the
   consumer. These are the slot begin and end, the submit, the present, the slot reset, the query owner
   (`query.c:53`, `query.c:190`) and the transform feedback counter merge (`vk_draw_shadow_commit`).

## Shared state and the kept decision

This is the bulk of the work, not the ring. `render_draw` reads `g_draw` to decide whether the previous draw's shaders
and pipeline still hold, and it writes `g_draw` for the next draw. `g_dyn` records what the command buffer already
binds. The replay's caches in `buffer.c`, `pipeline.c` and the GPU memory translation also assume `vk_lock`. Two
producers need one of two answers for each:

- The consumer owns the kept decision. The GPU thread evaluates `draw_kept` and the pipeline and shader keys in op
  order and passes the result in the snapshot. The worker then runs only the input-only preparation from slice 1,
  which is 8.2 to 8.9 ms of the 12.5 to 13.4 ms renderer call. The worker still emits the descriptor and staging
  packets for that draw, so they must be sequenced, but the kept state never leaves the consumer.
- The worker owns a private copy of the state for its run. The worker's `g_draw` copy is resynchronized whenever the
  GPU thread emits an op that changes it, such as a pass change, a clear or a callback. A single worker means the
  copies can stay in step, and the consumer applies the worker's state at the draw's sequence.

The recommendation is the first answer. It keeps the kept decision on one thread, which is exactly the state unit 50
showed cannot be split, and it matches the input-only measurement. The second answer is the fallback if the kept
evaluation turns out to be a large part of the 8.2 to 8.9 ms.

The caches are the second half. Each cache a draw touches is either made safe for two readers and a writer with its own
lock, or partitioned per producer. Slice 1 names the large ones: the buffer lookup and the vertex, index and constant
staging (`vk_buf_get_input`, `copy_restrided`, `vk_buf_copy_writable`), the descriptor writes (`stage_set`), the
pipeline lookup (`vk_pipeline_get_deferred`) and the shader variant. The plan's earlier note (`prep-worker-plan.md`,
"The worker and the ordering") already requires the caches to be keyed by content under their own locks and the write
tracking per thread.

## Slices and their exits

- Slice 3.0, sizing, read-only. A temporary probe counts the packets a draw emits, the share that is order-sensitive
  and the cost of one merge decision. It also counts the cache entries a draw touches under `vk_lock` today. Exit: a
  table of packets a draw and a yes or no on whether the merge is far below the 8 us render. If the merge is not, the
  plan stops and stays a record.
- Slice 3.1, one producer. The GPU thread tags its packets with a sequence and one consumer applies them in order. No
  worker yet. Exit: the frame and the shots are unchanged and `ctest` passes, so the sequencer is proved on the serial
  path.
- Slice 3.2, the worker on the sequencer. The whole draw moves to the worker as in stage 2, but on the worker's ring
  and without `vk_lock` across the draw. The consumer merges by sequence. Exit: the frame falls below the plateau, or
  the slice is reverted and recorded. This is the stage-2 retry that the sequencer makes different.
- Slice 3.3, the kept split. Only if 3.2 shows the kept state and the caches still serialize. The GPU thread keeps the
  kept decision and the worker runs the input-only preparation.

The workstream's exit is the same as `prep-worker-plan.md`: the recording at or under 12 ms, the frame under 16.7 ms,
`faults=0`, `dropped=0`, `missing=0`, `shown=1`, the draw counts equal to the current path within the run noise, and
the PPM mean absolute difference near zero. A slice that does not move the frame is reverted to the last good commit,
as unit 50 and stage 2 were.

## Size, risk and the decision

This is a new runtime layer and more than 300 lines over several sessions. The user approves the first code slice
before it starts, as `prep-worker-plan.md` asks.

- The first risk is the picture. A worker that misses a state word draws with a wrong pipeline, buffer or descriptor.
  The guards are `faults=0`, the draw counts and the PPM check, and this model cannot read an image, so a
  rendering-affecting change also needs the user's look at a shot.
- The second risk is a race in the caches or the kept state. The design keeps the kept decision on the consumer and
  makes each shared cache explicit, so a race is a correctness bug to fix, not a timing tweak.
- The third risk is that the merge itself costs more than the render it hides. Slice 3.0 measures that before a worker
  is written.
- Rollback: every slice is behind a setting whose default is the current path, so a failed slice is one revert.

The open question for the user is whether to take the sequencer at all. The alternative, recorded in
`prep-worker-thread.md`, is to accept the about 44 FPS plateau as the replay path's structural cost. The area load is
its own record (`stutter-analysis.md`) and is closed for the load worker.

## Files

`engine/src/nx/gpu/vk/record.c` (the sequence tag and the two-ring merge), a new `engine/src/nx/gpu/vk/draw_worker.c`
(the queue, the thread and its per-slot shadows), `engine/src/nx/gpu/vk/render.c` (the kept split and the shadow),
`engine/src/nx/gpu/vk/renderer.c` (the dispatch and the fallback), `engine/src/nx/gpu/vk/buffer.c` and
`engine/src/nx/gpu/vk/pipeline.c` (the cache safety), `engine/src/nx/gpu/gpu.h` (the snapshot and result types) and
`engine/src/nx/runtime/settings.txt` (the setting).

## Licenses

NXAevora is GPL-3.0-or-later. The sequencer and the worker are our own code. The Zelda ports' architecture is read as
a reference from their documents, not ported. Atmosphere is GPL-2.0-only: read it, never port it.
