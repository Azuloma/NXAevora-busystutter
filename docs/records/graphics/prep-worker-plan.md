<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
<!-- Copyright 2026 the NXAevora contributors -->

# The prep-worker plan, Option A continued

The user chose Option A on 2026-12-10 after C0, C1a and C2a: pass the ~44 FPS plateau with a structural change to the
serial recording. This file is the plan for that change. It is not a specification and it is not code. The user approves
the first code slice before it starts.

It builds on `graphics-path-plan.md`, `busy-time-analysis.md`, `parallel-replay-design.md`, `recompiler-comparison.md`,
`c0-frame-timeline.md`, `c1a-report-direct.md` and `c2-batch-reports.md`.

## What the measurements close

The named variants of Option A are already measured and closed, so this plan does not retry them.

- Fewer or batched renderer calls. The draw census (`busy-time-analysis.md`, "The draw census") holds 1,135,272 draws
  over 600 presents, 1,892 a frame, and 54.5 percent keep the previous draw's shaders and pipeline. The frame groups
  into a few passes, and the three depth-only targets carry 1,224 draws a frame. The residue is each draw's own
  vertex, index and constant data, which consecutive draws change, so merging the calls cannot remove it.
- A replay on more than one thread over the same chain. Unit 50 (`parallel-replay-design.md`) built the second chunk,
  the worker thread and its own slot, and got correct draws. The second chunk needs the first chunk's register file and
  host bind tables, which the first chunk produces, so the two threads record one after the other. The chunk chain's
  sum does not fall, and a stuck submission moved between slots.
- Frame-level guest overlap. The guest already waits 10 to 16 ms in `nvnSyncWait`, so moving the guest off the critical
  path removes no work. The GPU tail is small (unit 50: `tail_done` 1.1 to 2.5 ms), and the non-recording frame time is
  the release landing under `vk_lock`, which the project measured as total-CPU bound (`busy-time-analysis.md`, "The scan
  and the store outside the lock, tried").
- Imported memory pools and the cross-frame descriptor cache. Both were tried and are slower or neutral
  (`c1-host-import.md`, `busy-time-analysis.md`, "What the sets differ by").

## What is left

The frame is the GPU thread's recording, about 17 ms against a 6.2 ms GPU pass table, for about 1,890 draws. The
recording is 9 us a draw against the GPU's 3.3 us. The work is diffuse: no single function is a millisecond except the
per-draw setup, and every named cut has a do-not-retry entry. Raising the frame means doing the same work on more cores,
not doing less of it, and the machine has cores free: the release thread and one recorder thread are the only other
busy ones, and the guest threads spend most of the frame waiting.

The remaining lever is to move the per-draw preparation off the GPU thread. The recorder thread already makes the
`vkCmd*` calls from a ring, so the GPU thread's serial part is the replay's decode, the preparation of each draw's
Vulkan resources (buffer lookups and staging, descriptor sets, pipeline keys) and the enqueue of its commands. If the
preparation runs on one or two workers behind the replay, the GPU thread's serial part shrinks and the frame falls
toward the GPU's 6.2 ms.

## Why this is not the unit 50 chain

Unit 50 split the replay itself into two chunks that each need the previous chunk's live register state. This plan does
not split the replay or submit two chunks out of order. The GPU thread still walks every op in order and enqueues every
draw in order. It hands a worker a small, read-only copy of the per-draw inputs, and the worker produces the Vulkan
resources for that draw. The commands are then enqueued by the GPU thread in the same order as today, so the submission
order and the timeline stay serial.

The worker is safe to run ahead because the inputs are copied, not the live register file. A draw's inputs are the
register words the renderer reads, the constant-buffer binds, the dirty groups and the draw's own arguments. The
renderer's shared state (`g_dyn`, `g_rp`, the recorder ring) stays on the GPU thread, so the pass and the kept-draw
decision remain serial.

## The snapshot

The first code slice is the input snapshot, because its size and cost decide the whole plan. Copying the whole
`GpuChannel` is not possible: it holds `mme_code[0x2000]`, `mme_code_batch[0x2000]` and `mme_params[0x10000]`, about
300 KiB, which at 1,890 draws a frame is far too much. The snapshot must carry only what `render_draw` reads:

- `r3d` only at the words the renderer names, not the whole 0x1000-word file.
- `r3d_dirty`, `r3d_shadow` (the MME shadow), `shadow_mode`.
- `cbind[5][18]`, `cbind_size[5][18]`.
- `r3d[0x1D1]` and the transform-feedback controls and layouts (`0x1C0`, `0xA00`).
- the draw's own arguments and the instance count.

The slice measures the copied byte count and the copy cost a draw. At 2 KiB a draw the copy is about 0.15 us and
0.3 ms a frame, which the plan accepts. At 16 KiB it is 2 ms and the plan stops.

## The worker and the ordering

- A worker takes a prepared snapshot and runs the preparation that reads only it: the buffer lookups and the staging
  copy, the pipeline key, the descriptor writes. It does not bind, draw or touch `g_dyn` or `g_rp`.
- The GPU thread assembles the result through the recorder ring in the op order. A draw whose preparation is not ready
  waits for it, which is the back-pressure. A draw that the worker path cannot prepare falls back to the current
  `render_draw` on the GPU thread, as the Maxwell path is the fallback today.
- Shared caches stay as they are: the GPU memory translation is read-mostly, the descriptor and pipeline caches are
  keyed by content under their locks, and the write tracking is per thread where the sampler writes it. The landing
  still follows the submission order.
- The stage is behind a setting with the current path as the default, so a failed stage is one revert.

## The first slice, and the exit

Slice 1 is a temporary read-only probe on the current build, like C0 and unit 38. It times the renderer's input-only
part against its shared-state part and copies the candidate snapshot per draw to measure its bytes and cost, then
reverts. It answers whether the prep can move and what it would save. Record in `prep-worker-split.md`.

Exit of slice 1: a table of the input-only and shared parts a draw, the snapshot bytes and cost a draw, and a decision
on whether to build the worker. If the input-only part is under half the renderer call or the snapshot is over 4 KiB a
draw, the plan stops and records why.

The workstream's exit: the recording is at or under 12 ms, the frame under 16.7 ms, `faults=0`, `dropped=0`,
`missing=0`, `shown=1`, the draw counts equal to the current path within the run noise, and the PPM mean absolute
difference near zero. If the frame does not move, the slice is reverted and recorded, as unit 50 was.

## Size and risk

- This is a new runtime layer and more than 300 lines, over several sessions. The user has chosen Option A, and the
  user sees the first slice's design before the worker is written.
- The main risk is the picture: a snapshot that misses a word the renderer reads, or a worker that touches shared state,
  draws with a wrong pipeline, buffer or descriptor. `faults=0`, the draw record and the PPM check are the guard, and
  this model cannot read an image, so a rendering-affecting change also needs the user's look at a shot.
- The second risk is a race. The plan copies the inputs, keeps the shared state on the GPU thread, and falls back on any
  unknown, so a race is a correctness bug to fix, not a timing tweak.
- The third risk is that the preparation is not separable: if most of the renderer call turns out to read the pass or the
  kept-draw state, slice 1 measures that and the plan stops without a worker.
- Rollback: each stage keeps the current path behind a setting, and a stage that does not move the frame is reverted to
  the last good commit.

## Files, when the worker is built

`engine/src/nx/gpu/vk/render.c` (the draw path and the split between input-only and shared state),
`engine/src/nx/gpu/vk/buffer.c` (the buffer lookup and staging the worker runs), `engine/src/nx/gpu/vk/renderer.c`
(the hand-off and the fallback), `engine/src/nx/gpu/gpu.h` (the snapshot type), a new worker file for the thread and
its queue, and `engine/src/nx/runtime/settings.txt` (the setting).

## Licenses

NXAevora is GPL-3.0-or-later. The worker and the snapshot are our own code. The Zelda ports' architecture is read as a
reference from their documents, not ported. Atmosphere is GPL-2.0-only: read it, never port it.
