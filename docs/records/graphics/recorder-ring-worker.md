<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
<!-- Copyright 2026 the NXAevora contributors -->

# The draw worker on the sequencer, slice 3.2, tried

Slice 3.2 of `recorder-ring-plan.md` was built and reverted: the whole draw moved to a worker thread on its own ring,
the GPU recorder merged the two rings by draw sequence, and the GPU thread's draw post did not take `vk_lock`. The
implementation never completed a frame. It deadlocked in the draw path, and the deadlocks are structural, not a bug to
finish. This file records what was built, the three waits that formed the cycle, and what the next slice must change.

## What was built

- New `engine/src/nx/gpu/vk/draw_worker.c`: a 16-slot job queue, a per-job shadow `GpuChannel` with a copy of the
  inline indices, the worker thread, and `vk_draw_sync` / `vk_draw_wait_bytes`.
- `vkr_draw` (`renderer.c`) posted the draw when `nvn_rec_sequence` and `nvn_draw_worker` were both on, instead of
  taking `vk_lock` and rendering. The post gathers into the job, takes the frame's command buffer, opens the draw's
  sequence and queues the job.
- The worker binds the job's frame slot and command buffer, renders the shadow under `vk_lock`, writes the transform
  feedback counters back, and publishes the worker ring.
- `record.c` gained the merge: the GPU recorder's consumer applies the worker ring up to a GPU packet's sequence before
  that packet, and waits for the worker's `done_seq` when the draw is not produced yet. The worker holds `vk_lock`
  across its draw.
- The GPU thread's draw post does not take `vk_lock`, so it can run ahead of the worker. Every depth-0 `vk_lock`
  acquisition on the GPU thread first waits for the posted draws, so the worker's pass/kept/cache state stays ordered
  with the GPU thread's renderer operations. Slices are made by the GPU thread in the draw post (the worker does not
  submit), and guest writes check the posted draws' constant-buffer ranges.

## The waits that formed the cycle

1. The first build opened the draw's sequence before the slice submit. The submit packet then named a draw that was
   not in the worker queue, the consumer waited for it, and the GPU thread could block inside `vk_lock` before posting
   it. Fixed by opening the sequence after the slice and immediately before the post.
2. `vkr_before_write` called the range wait under `vk_lock`. The worker needs that lock for its draw, so the writer held
   the lock the worker needed. Fixed by waiting only at depth 0; a write under the lock relies on the lock acquisition
   for ordering.
3. The remaining hang: the worker waits for `vk_lock` (owner thread 27700) while the GPU thread's `vk_draw_sync` and
   the recorder's `worker_drain_to` also wait for the worker. The GPU thread does not hold the lock there, so the cycle
   runs through another `vk_lock` holder that is itself waiting on the recorder ring drain, which cannot finish until
   the worker draws. The exact holder was not named before the revert.

The last hang reproduced at draw 7 and, after the second fix, at draws 172 and 13,640; the title and the area load
were reached in some runs, so the path is exercised but not stable. There is no frame measurement to report.

## Reading

Holding `vk_lock` in the worker while the GPU thread decodes ahead only works if no `vk_lock` holder ever waits on the
recorder ring. The engine has such holders (`vk_rec_sync` waits for the ring under `vk_lock` when it is called at depth
0 and can be entered from other threads), and the recorder's merge waits for the worker. That is a cycle the whole-draw
worker cannot break by tuning. It confirms the plan's own recommendation: slice 3.3 must move the kept decision and the
draw-path caches to the consumer and keep the worker away from `vk_lock` and from the pass, so the GPU thread's
`vk_lock` holders never depend on the worker's draw.

The useful pieces for 3.3: the draw post can run without `vk_lock`; the sequence must open after any slice submit and
just before the job is visible; the recorder can merge two rings by sequence with `done_seq`; and the constant range
wait belongs outside `vk_lock`.

## The tree

The code was reverted to `8c88b4f6`. The clean build's `ctest` is 294/294 (5 skipped) and the deployed exe is a clean
build of the tree, sha `4462705355E4ED003B1DF41B575F90E7B00A2508355D47B971A48E3CED762BCF`. The run files are
`sq_off.out` (the serial baseline, 2643 frames, steady `gpu_ms` 17.9 to 18.3) and `sq_on*.out` (the hung worker runs)
in `C:\Users\Azunel\AppData\Local\Temp\opencode\busy\`.
