<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
<!-- Copyright 2026 the NXAevora contributors -->

# C2, the draw send split

The measurement of `graphics-path-plan.md`'s C2, the direct draw interface. The task file asked for the draw send split
by bind groups, the renderer draw and the descriptor sets before a larger direct entry was written. A temporary probe
behind the existing `SNX_ARCEUS_PERF_TIMES=1` and `SNX_ARCEUS_PERF_PROBES=1` did the split. It answers that the draw
send is the renderer's flush of the deferred draw, not the Maxwell register methods, so C2's larger piece is closed and
no code is added.

## The probe

`nvn_native.c` timed `replay_bind_send_all` and the draw words inside `replay_host_draw_sent`, `renderer.c` timed the
`vk_lock` and `vk_render_draw` pair of `vkr_draw`, and `render.c` timed the `stage_set` wrapper and `desc_set_cached`.
The counts went into new `perf_p29` buckets and were printed as `split=bind/draww/render/stageset/descset n=render/bind`
ms a frame. The probe was then reverted with `git checkout`, the source was rebuilt clean (exe `E77B9C1E`) and `ctest`
was 294/294 (5 skipped).

The run is the same village save and script of the last units, 50 s, with the probe. The steady window is 600 presents
from about 47 s:

| bucket | ms a frame | calls a frame | per call |
| --- | --- | --- | --- |
| bind send, `replay_bind_send_all` | 7.043 | 1776 | 4.0 us |
| draw words, build and send | 1.885 | 1895 | 1.0 us |
| renderer, `vk_lock` + `vk_render_draw` | 18.323 | 1895 | 9.7 us |
| stage sets, inside the renderer | 3.151 | | |
| descriptor cache, inside the stage sets | 0.507 | | |

The same frame is `start_end=25.987` ms in `perf-times`, and the replay records 1894.5 draws. The probe build ran at
34.7 FPS against the quiet build's about 44, so the window is heavier than the quiet one. The split is a comparison
inside one build. The A/B numbers stay the ones of `c1a-report-direct.md` and `c2-batch-reports.md`.

## Reading

The renderer call is 18.3 ms of the 26.0 ms recording, at 9.7 us a draw. That is the draw send. The renderer is where
the vertices, the constant buffers, the textures, the descriptor sets and the commands are prepared and pushed into
the recorder's ring, and `render_draw`'s own self time is the top of the symbolized profile at about 5 points. Its
named pieces were measured before: the buffer change hash and the vertex staging (units 28 to 33), the descriptor
sets (units 31 to 33) and the per-draw setup (units 34 and 38). Each is small and each has a do-not-retry entry.

The bind send's 7.0 ms is not the builder words. The whole replay's symbolized self time is about 1 ms a frame
(`bind_word` 0.81, `replay_sink_method` 0.68, `maxwell3d_method` 0.70, `replay_host_draw_sent` 1.02 and `method_acts`
1.20, which also runs the game's own macros). The build is already the direct form since `SNX_ARCEUS_PERF_REPLAY=3`:
`bind_word` and `bind_value` call the sink and the sink calls `maxwell3d_method`, with no intermediate word stream on
the shipped path. The bind send pays its 4.0 us because the first changed register of the next draw flushes the
deferred draw inside it, so most of the bucket is the previous draw's 9.7 us renderer call. The draw words' 1.0 us is
the draw method and the queue, and `queue_draw` flushes the earlier draw when the state differs there instead.

The register counts agree. A draw's binds write 41.0 3D register methods and 17.9 of them write the value the register
already holds. `maxwell3d_method` already stores nothing for those, and unit 37 skipped the groups that repeat their
array or buffer, so the residue is the per-object state of a draw that changed. The earlier method-level same-value
skip and the inlining of `nvn_oplist_next` were measured neutral (units 33 and 34).

## Decision

C2's exit is not reached and is not reachable by the direct entry as planned. The `maxwell3d_method` and `method_acts`
points are about 1 ms together and already carry the direct sink. Removing the hop would leave the 9.7 us renderer
call, so the frame would not fall by 1 ms. The larger direct draw interface would add a second state bridge from the
NVN ops to `render.c` beside the Maxwell registers, and the renderer would still read the same per-object data.

The draw send is the renderer's flush of the deferred draw, so the recording's cost is the per-draw renderer work that
the earlier units measured and closed one piece at a time. The frame is the serial recording (unit 37: about 17 ms of
recording against a 6.2 ms GPU pass table, and the guest already waits 10 to 16 ms in `nvnSyncWait`). C3's frame
overlap moves the guest off the critical path, which is already off it. The parallel replay of Option A was built and
reverted (unit 50). The ceiling the runtime reaches on this path is therefore about 44 FPS, and no contained draw-send
block is left to take.

The next real lever, if the user wants to pass the ceiling, is a structural change to the recording itself: fewer
renderer calls by batching draws that share their per-object data, or a replay on more than one thread with the state
and cache partitioning that Option A needs. Both are larger than this unit and are a decision for the user. The area
load keeps its own record (`stutter-analysis.md`).
