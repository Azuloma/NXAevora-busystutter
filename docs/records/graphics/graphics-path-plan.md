<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
<!-- Copyright 2026 the NXAevora contributors -->

# The graphics path plan, Option C

Chosen by the user on 2026-12-10: fund a larger graphics-path change instead of the small texture-hash lever. This file
is the plan. It is not a specification and it is not code. The user approves the plan before the first code unit. It
builds on `docs/records/analysis/recompiler-comparison.md`, `docs/records/analysis/busy-time-analysis.md` and the
stage 4 and 5 design in `docs/records/graphics/nvn-design.md`.

## The measured problem

The steady village is about 44.3 to 44.6 FPS, a frame of about 22.5 ms. The GPU thread records about 17 ms, the GPU's
own passes are about 6.2 ms, the present is under 1 ms, the guest CPU is about 3 ms, and the GPU thread waits about
5.4 ms for the GPU tail. The village records about 1,890 draws a frame, about 9 µs a draw against the GPU's 3.3 µs.

The recording is not one block. The symbolized GPU thread tops at `render_draw` 5.6 points (about 1.3 ms), the host
`memcpy` 3.0 and 1.1, XXH3's long loop 2.7, `nvn_oplist_append` 2.1, `method_acts` 1.7, `buf_get` 1.5,
`desc_set_cached` 1.4, `stage_set` 1.4, `write_pages_since` 1.3, the `gmmu` lookups 1.3 and 0.7 and 1.2,
`replay_list_at` 1.1, `pend_hit` 1.1 and `maxwell3d_method` 1.1. The gap to 60 FPS is about 6 ms, and no single block
holds it, so the change is structural, not a cut.

## What the Zelda ports do that NXAevora does not

The comparison records four pieces. NXAevora already keeps the per-draw pipeline, descriptor set and shader when the
state holds (54.5% of the draws in one census), and it prepares shaders ahead of play. The other three are the plan.

| Piece | TotK, Savage Wind and LAS | NXAevora today |
| --- | --- | --- |
| The replay path | NVN commands turn into Vulkan commands directly (`vk_exec*.c`) | NVN ops turn into Maxwell 3D methods, and the Maxwell backend decodes those into Vulkan |
| The memory path | The game's pools are host-imported (`VK_EXT_external_memory_host`), a write watch uploads the CPU's changed pages, a change mask records the GPU's words | Imported pools are refused (`nvn-native: imported memory pool not supported`), and a range is hashed and then copied into a staging ring |
| The frame cycle | The game builds frame N+1 while the GPU still runs frame N (`sync_ahead`), with guards for the in-flight reads | The game waits at its present and sync points until the GPU thread has replayed and presented the frame |
| Per-draw cache | Reused descriptors, uniforms and shaders | Already present |

The Maxwell hop is only about 2 to 3 points of the recording, so a direct draw path alone cannot close 6 ms. The memory
path and the overlap are the larger pieces, and the memory path is also what makes the overlap safe.

## The target

60 FPS, a frame of 16.7 ms or less, as the aim. The plan records the ceiling honestly if it is not reached. A stage
that does not move the frame is reverted and recorded, as unit 50 and the off-thread staging were. Every stage keeps the
old path behind a setting and the `nvn_legacy` switch, so a failed stage is one revert.

## The workstreams

Each workstream is one or more verified units. Each has a switch, a measurement and an exit condition. The order is
C0, C1a, C1, C2, C3, C4.

### C0, the frame timeline (one session, a probe, no landing)

The sampling profiler names where the thread is, not what bounds the frame. A temporary log-only probe (reverted after
the runs) timestamps one frame end to end: the guest's record of the next frame, the submit, the `frame_run` queue
latency, the op walk, the bind sends, the draw words, the Maxwell decode, the renderer entry, the submit, the GPU pass
span, the present and the sync wait. It writes one line per 600 presents, not one per frame.

Exit: a table that splits the 17 ms into named buckets, and a one-line decision that names the first code change. This
is the only measurement-only workstream, and it is cheap.

Result (2026-12-10): done in `c0-frame-timeline.md`. The steady frame of 22.6 ms records 18.9 to 19.2 ms, of which the
GPU ops are 7.4 ms: transform feedback's end 5.4 to 5.5 ms (332 a frame, four count reports each) and the report
counter 1.5 ms (488 a frame). The draw translation is 7.0 ms and the op walk 3.8 ms. Each report goes through
`vk_release_write` and the release queue, though its value is made up on the CPU. The first code change is a direct
report write when no pending GPU result covers the address: the new C1a below.

### C1a, the report writes (the finding of C0)

Goal: a report counter or a transform feedback count report whose address no pending GPU result covers and no queued
release overlaps is written to guest memory by the GPU thread and stamped (`gpu_mem_written`), not queued through
`release()`. Otherwise the release queue stays.

Files: `vk/release.c` (`vk_release_write`, `release`, the page index), `gpu/gpu.c` (`gpu_release_write`),
`maxwell/engines.c` (`report_write`, `counter_report`). Switch: a debug setting `nvn_report_direct` (off is today's
queue).

Exit: the transform feedback end and report counter buckets fall under 0.5 ms, the steady frame is under 16.7 ms,
`faults=0`, `dropped=0`, `missing=0`, the report values match the release-queue path on the same run (a temporary log
of the written reports) and the PPM mean absolute difference is near zero.

Risk: a wrong "no pending" writes a stale count. The reports are counts, not picture bytes, so a temporary log of the
values and the draw record are the check; the PPM check alone would not see it.

Result (2026-12-10): done in `c1a-report-direct.md`. The report counter and the transform feedback count report are
written directly when the GPU thread finds no storage image, no page of `g_pend_any` (results, compute, queued
releases) and no render target page over their bytes, behind `nvn_report_direct` (default 1). The interleaved A/B on the
same build is 21.2 to 21.5 ms against 22.4 to 23.5 ms, about 1.6 to 2 ms. The two handlers' cost falls from about 5.0 to
4.5 ms, so the exit is not reached: the release queue was about 0.5 ms of C0's 7.0 ms, and the rest is the word
build and decode, the Maxwell methods, `query_get` and the write stamp. C1 is next.

### C1, the memory path (the largest lever)

Goal: stop copying the game's buffers into a staging ring for each range, and hash the range only when the write record
cannot answer. Two mechanisms, in this order:

1. A persistent per-pool mirror (a host-visible `VkBuffer` per memory pool) that the frame fills from the pages it
   reads, and the draws bind with a pool base plus an offset. The copy is once per submit for the pages the frame
   reads, not once per range per draw, and the hash of a range leaves the recording.
2. A direct host import through `VK_EXT_external_memory_host` where the device offers it, with the mirror as the
   fallback. The game's own fences and the engine's write record then guard the in-flight reads.

Files: `engine/src/nx/gpu/vk/buffer.c` (`buf_get`, `buf_copy_writable`, the staging rings), `vk/memory.c`, `vk/device.c`
(the extension list and the `has_*` checks), `gpu/gpu.c` (`gmmu_run`, `gmem_host`) and `maxwell3d.c` (the page record).
Switch: a debug setting `nvn_pool_mirror` (off is today's staging).

Exit: the host `memcpy` and the per-range XXH3 leave the profile, the frame falls by 2 ms or more, `faults=0`,
`dropped=0`, `missing=0`, and a PPM mean absolute difference against the current build is near zero.

Risk: coherence and alignment of an imported host pointer, and a missed write. A wrong byte shows as a picture fault,
which the PPM check and the faults line catch.

Result (2026-12-10): the host import was built first (user decision 3) and closed in `c1-host-import.md`. The device
offers `VK_EXT_external_memory_host` (alignment 4096); every normal pool's pitch range was imported behind
`nvn_pool_mirror` (default 0) and `buf_get` bound the pool buffer directly. Two interleaved 60 s village runs: the steady
frame is 21.96 and 22.00 ms with it against 21.61 and 21.45 ms without, and `gpu_ms` 18.27 and 18.84 against 17.87 and
18.06. It is slower because the own path already keeps stable ranges in device-local memory and the import moves them to
host memory over PCIe; its CPU saving is the 3.8 MB that would stage, about 0.6 ms, below the exit. Reverted. The next
candidate is a staged-only import or mirror that keeps the own path, or a write-record path that drops the own page hash
without moving its data, and then C2.

### C2, the direct draw interface

Goal: the op list's draw and bind state feed the renderer's draw entry directly, skipping the Maxwell register methods
for the common set (draw, bind state, buffer, texture, program, viewport and scissor). The replay already carries the
high-level ops in `nvn_cmdlist.h`, and the renderer already has the kept path at `render.c:3248`. The Maxwell path stays
as the fallback for an op the direct path refuses.

Files: a new env in `nvn_replay.h`, the handlers in `nvn_native.c` (`replay_host_draw_sent`, the bind sends), a direct
entry next to `vk_render_draw`, and the state bridge in `vk/render.c`.

Exit: the `maxwell3d_method` and `method_acts` points leave the recording, the frame falls by 1 ms or more, and the
picture and the draw counts match the Maxwell path on the same run.

Risk: the direct entry must see the exact state the Maxwell registers held. A missing update gives a wrong draw or a
missing draw, which the draw record (`nvn_drawrec=1`) and the PPM check catch.

First slice (2026-12-10): `c2-batch-reports.md`. The made-up report writes skip the Maxwell report method words
(`nvn_report_words`, default 0), and the four transform feedback count reports, the same value at consecutive
addresses, go as one 16-byte direct write. Three interleaved 45 s village pairs: 21.07 against 21.56 ms for the frame
and 17.51 against 17.93 ms of GPU thread CPU, about 0.45 ms. The method-word skip alone is neutral; the batch is the
win. Below C2's exit, which stays open for the larger draw-state work.

Result (2026-12-10, `c2-draw-send-split.md`): the draw send was split by a temporary probe. The renderer call
(`vkr_draw`'s `vk_lock` and `vk_render_draw`) is 18.3 ms of the 26.0 ms recording at 9.7 us a draw, the bind send is
7.0 ms and the draw words 1.9 ms, and the replay's own symbolized self time is about 1 ms. The bind send is mostly the
previous draw's renderer flush, which the next draw's first changed register runs inside it, and the shipped builder is
already the direct sink (`SNX_ARCEUS_PERF_REPLAY=3`), so C2's exit is not reachable by skipping the Maxwell hop. The
larger direct entry is closed. The recording is the frame, the guest already waits in `nvnSyncWait`, and the plateau is
about 44 FPS. Passing it is a structural change to the recording (fewer or batched renderer calls, or a multi-thread
replay) and is a decision for the user.

### C3, frame-level overlap

Goal: the game records frame N+1 while the GPU thread replays frame N, as the Zelda ports' `sync_ahead` does. The
memory path of C1 is the guard: the GPU reads the mirror, not the live guest bytes, so the game's write to a buffer
cannot change the frame in flight. The present and the fences move to the frame they belong to.

Files: `nvn_frame.c`, the queue and window handlers in `nvn_native.c`, `gpu/gpu.c`'s queue lock, and the pace in
`present_pace`.

Exit: the guest CPU leaves the critical path, the frame falls toward the larger of the recording and the GPU, with no
fault line and no tear in the PPM check.

Risk: the highest of the plan. A missed fence or a stale read shows as a one-frame fault that depends on the scene. It
comes last because C1 must make it safe first.

### C4, consolidate and measure

Remove the losing switches, make the winners the defaults, update `docs/dev/engine/nvn-vulkan.md` and
`docs/build/runtime-changes.md`, and take the before and after numbers on the same save and script. Keep `nvn_legacy`
as the comparison path.

## Order and why

C0 first because it is cheap and it stops the plan from chasing the wrong block. It found the report writes, so C1a
comes next: it is 7 ms of the frame and needs no new memory layer. C1 follows because it is the largest named
mechanism and it is the guard C3 needs. C2 after C1 because it is the smaller win and it touches the same replay. C3
last because it is the riskiest and must not be built on an unsafe memory path. C4 closes.

## Risks and rollback

- Picture faults are the main risk. Every stage checks `faults=0`, `dropped=0`, `missing=0`, the draw record's counts
  and a PPM mean absolute difference against the last good build on the same shot.
- Each stage lands behind a setting with the old path as the default until its exit condition is met. A stage that does
  not move the frame is reverted and recorded, and `main` stays at the last good commit.
- The device may lack `VK_EXT_external_memory_host`. The mirror path must then carry the stage alone.
- This model cannot read a screenshot. The PPM difference and the numeric faults are the picture check, and the user
  looks at a shot when a change is rendering-affecting and the numbers are not enough.

## Licenses

NXAevora is GPL-3.0-or-later. The host-memory import and the write watch may be read from yuzu (GPL-3.0-or-later) and
Ryujinx (MIT) as references, with their copyright lines, the source named, and a row in `docs/CREDITS.md`. Atmosphere
is GPL-2.0-only: read it, never port it. Disassembly of the game is a reference only, never code in the engine.

## Decisions for the user

1. Approve this plan and its order (C0, C1, C2, C3, C4), or change the order or drop a workstream.
2. The aim is 60 FPS. Confirm, or set a different target and keep the current record.
3. The host import is tried first where the device offers `VK_EXT_external_memory_host`, with the mirror as the
   fallback. Confirm, or require the mirror only.

## Exit condition of the task

The steady village has a measured frame at or under 16.7 ms with the picture intact and the tests green, or the plan
records the ceiling that the runtime reaches and why the rest is structural. The area load keeps its own record.
