<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
<!-- Copyright 2026 the NXAevora contributors -->

# Parallel replay: a design for Option A

Subject: how the frame job's replay could run on more than one thread to pass the ~44 FPS plateau. This is the design
note that unit 38 asked for. It coded nothing when written; unit 40 added the split and the channel copy it names
(section "Stage 1, step 1, landed in unit 40"). It holds the unit 36 source, the village script and the same save. The
numbers are from `busy-time-analysis.md`, sections "What sets the frame, on the unit 36 exe" and "The structural
lever, sized (unit 38)".

## The frame as it is

One GPU thread runs the frame jobs from a queue (`gpu.c`, `run_pass`). A frame job replays the queue's pending command
lists in order (`nvn_native.c`, `frame_replay_lists`), with one `NvnNativeReplayHost` per job (the bind tables) on
`job->channel`, the queue's private `GpuChannel` (`q->channel`, opened at `QueueInitialize`). The channel keeps the
engine's sequential state: the 3D register file `r3d[]`, its dirty groups, the constant-buffer binds `cbind`, the
macros `mme*`, transform feedback `xfb*` and the inline indices. Each `maxwell3d_method` writes that state, and a draw
reads it back in `render.c`, which records Vulkan commands through `rec_push` into the recorder ring. A separate
"Vulkan recorder" thread makes the `vkCmd*` calls in order (`record.c`). A frame ends at `frame_end`, which increments
the queue's syncpoint (`gpu_stream_incr`), then `frame_show` presents and `vk_frame_next` rotates the two frame slots
(`VK_FRAMES` 2 in `vk.h`).

The steady village keeps one frame in flight: the frame line shows one fence and one acquire a frame, and the guest
thread is about two thirds of its time in `nvnSyncWait`, which returns only when the post's syncpoint value is
incremented at `frame_end`. So a second frame is not posted while the first frame's replay runs. The 22.5 ms frame is
the GPU thread's ~17 ms replay plus a ~5.5 ms wait for the GPU tail, against 6.2 ms of GPU passes and 1892 draws at
about 9 µs a draw.

## Where the op stream can break

The stream is sequential at three levels: the ops within a list, the list order within a frame, and the frame order.
A break for a second thread must be a point where the channel state is known, because a method only means something
relative to the registers before it. There are two kinds of break.

- A present. It already ends a frame job and increments the syncpoint. But the guest waits on that same increment at
  `nvnSyncWait`, so in the steady village the next frame's lists are not posted until the replay ends. A split across
  frames would help only a game that keeps two or more frames in flight, and this one does not.
- A saved register snapshot. A thread can replay a chunk from a copy of `GpuChannel` (the `r3d[]` file, the bind
  tables, `cbind`, the macros and the transform-feedback pointers) taken at a chosen op. The chunk then does not need
  the previous chunk's live thread state. The natural op to split at is a `SetRenderTargets` or a `Barrier`: it ends
  a render pass, so the chunk starts a pass of its own and the renderer's kept-draw state (`g_dyn`) can be reset
  without affecting the other chunk.

The fine-grained break is therefore inside a frame, at a pass boundary, not at an arbitrary draw. The draw census says
the frame groups into a few passes over five targets (three depth-only, one 64x64 color, one 1920x1080 color), so
there are pass boundaries to use. The 27 sub-slices a frame are readbacks the guest waits on, not free breaks.

## What a worker needs of its own

- A channel register file. One queue has one private channel today. A worker that replays a chunk needs its own copy
  of `GpuChannel`'s replay state (at least `r3d`, `r3d_dirty`, `r3d_shadow`, `shadow_mode`, `cbind`, `mme*`, `xfb*`,
  `inline_indices`), taken from the snapshot at the split. The GPU memory mapping table and the puller registers it
  shares can stay common and read-mostly.
- A host state. `NvnNativeReplayHost` is already per job. Each worker makes its own, seeded from the snapshot's bind
  tables so a bind of the same value still reaches the renderer once.
- A renderer state. `render.c` keeps the current pass, `g_dyn` (keyed by `vk_cb_begun`), the bound sets and the
  command buffer. A worker needs its own command buffer and a frame slot. With `VK_FRAMES` 2 there is one slot per
  worker at most. The recorder ring is one ordered ring today, so two workers either record into two command buffers
  and submit them in order, or the ring becomes multi-producer with a sequencer.
- A submission order. The timeline semaphore `g_gsem` values must follow the stream order: chunk 1 submits and
  signals n, chunk 2 submits waiting on n and signals n + 1, and the present waits on the last value. The window
  image and its acquire semaphore must be ordered the same way.

## Shared state and its ownership

- The GPU memory translation (`nvdrv.c`: `gmmu_l1_index`, `gmmu_aliases`) maps guest addresses to host pages. Every
  draw's buffer and texture lookup reads it, and the game's mapping calls change it. It is rare to change, so a
  worker can read a snapshot published at a break, or take a read lock. A per-worker copy is not needed.
- The buffer cache and the staging rings (`buffer.c`: the own and staged entries, `Frame.stage` and `output`) are per
  frame slot, so two workers in two slots do not share them. The entry table is global and read-mostly under the
  existing lock.
- The page write tracking (`write_pages.c`: `g_wcpu`, `g_wgpu`, `g_wgpu_foreign`) is global and is lock-free today
  only because one replay thread writes it. Two workers need per-thread stamps, merged at the break, or a lock.
- The release path (`release.c`, `vk_lock`, the `g_out` results) lands GPU-written bytes in submission order. It is
  keyed by submission and already gated on `vk_lock`. Out-of-order recording must still land in submission order, so
  the release order follows the submit order, not the record order.
- The descriptor and pipeline caches are keyed by content and are safe to share read-mostly under their existing
  locks.

## Shape of the change

- Stage 1. Split one frame at its pass boundaries into two chunks. Snapshot the channel at each boundary, replay the
  chunks on two replay threads into two command buffers, and submit them in stream order on the timeline semaphore.
  Keep one presenter. Measure the `start_end` and `perf:` FPS. This is the experiment that tells whether the replay
  halves.
- Stage 2. If the snapshot and the hand-off cost too much, move the split to the frame's own pass sequence from the
  census (the depth-only targets first) so the boundary is stable and the snapshot is small.
- Stage 3. Partition the global caches (`gmmu`, `write_pages`) by worker, or add the locks, only where a profile says
  they cost. The recorder ring becomes ordered multi-producer only if stage 1 shows it is the new bound.

## How to tell it works, and the risk

- The picture. A chunk that starts from a wrong register state draws with the wrong pipeline or buffers. The frame
  line's `faults=0`, `missing=0` and `dropped=0`, and the existing `--shot` screenshots, are the check. This model
  cannot read an image, so the picture is the user's check or a numerical one built first.
- The frame. The target is a recording under 11 ms, so the GPU's 6.2 ms bounds the frame and vsync holds 60 FPS.
  Measure with the `perf:` FPS lines and `nvn_measure`/`SNX_ARCEUS_PERF_TIMES` `start_end`.
- The risk is to the picture and to the submission order, not to a crash. A wrong split can be found by comparing
  the frame's `draws` and `methods` counts against the serial replay.

## Decision

This is a new runtime layer, more than 300 lines, and multi-session. Stage 1 alone is the experiment. If the user
accepts the plateau instead (Option C), this note records why the ~44 FPS frame is the serial replay and not a
setting. The user approved Option A on 2026-12-10.

## Stage 1, step 1, landed in unit 40

`nvn_replay_list_span` (`gpu/nvn/nvn_replay.c`) replays the ops of one list in `[begin, end)`, so a list can end at an
op and be picked up at that op. `frame_replay_lists` (`gpu/nvn/nvn_native.c`) finds the first `SetRenderTargets` at or
after half the frame's lists, replays up to it, takes a deep copy of the `GpuChannel` (new
`gpu/channel_copy.{c,h}`, the whole register state and the two heap buffers), copies the replay host, and replays the
rest on the copy. The copy is committed back to the queue's channel at the end, so the next frame starts where a serial
replay would leave it. This is still on one thread and off by default; `SNX_ARCEUS_PARALLEL_REPLAY=1` turns it on. It
exists to prove the split point and the two pieces the worker will need, the channel copy and a host of its own, on
the game's real command streams. In the village at the same script, 75 s runs gave the same frame rate and the same
draws with the flag on as off, `faults=0`, `dropped=0`, `missing=0`, and a picture difference under the run noise.
Tests: `gpu_channel_copy` and the split span case of `nvn_replay`.

Step 2 is the thread: replay the second part on a worker with its own command buffer and its own renderer state, submit
the two buffers in stream order on the timeline semaphore, and measure `start_end` and the `perf:` FPS. The renderer's
pass state (`g_rp`), the kept-draw state (`g_dyn`) and the per-slot command buffer and staging are globals today, so
that step must make them per worker before two replays can run at once.

Unit 41 made the first part per slot. `g_rp` and `g_dyn` (`gpu/vk/render.c`) and the begun-command-buffer counter
(`g_cb_begun`, `gpu/vk/cmd.c`) are arrays indexed by `vk_frame_slot()`, so the other `VK_FRAMES` slot keeps its own open
pass and its own kept draws. What is still one per process is the current slot (`g_cur`), the command buffer that
`vk_cmd` picks and the recorder ring, so a worker still needs its own slot binding and its own recording path.

## Unit 42

The recorder is a `Rec` context (`gpu/vk/record.c`): one 4 MB ring, one recorder thread and one current command buffer,
selected by the producer through the thread local `t_rec`. `vk_rec_worker_bind` gives a replay worker its own context,
so its commands never share a write position with the GPU thread's ring, and `g_submit_m` serializes the two recorder
threads' `vkQueueSubmit2` and `vkQueuePresentKHR`. The frame slot is per thread too: `vk_frame_slot` returns the slot a
worker binds with `vk_frame_slot_bind`, and every other thread follows `g_cur`, so `vk_cmd`, the staging rings, the
descriptor pools and `vk_cb_begun` follow the worker. Nothing binds the worker yet: the game still runs one ring and one
recorder thread, and the run is neutral (43.3 to 44.3 FPS against 44.1 to 44.9 for unit 41 in the same session).

What the worker unit still needs is the thread itself: it binds `(g_cur + VK_FRAMES - 1) % VK_FRAMES` and its recorder,
replays the second chunk with the copied channel and host, and its submission must be pushed after the first chunk's and
wait on its timeline value. The submission order is the part the two contexts do not give: `g_submit_m` only keeps the
queue calls apart. The frame lifecycle (`vk_frame_next`, `vk_frame_check`, the acquire, the present and `g_cur`) stays
the GPU thread's, so the worker must not call `submit` or advance the slot.

## Unit 43

The split that units 40 to 42 build on never ran. `frame_find_split` looked for a top-level
`NVN_OP_SET_RENDER_TARGETS`, but a frame's top-level lists are `CALL` wrappers: the render targets, barriers and draws
are in the lists they call, so `SNX_ARCEUS_PARALLEL_REPLAY=1` logged its line and then every frame took the serial
path. Unit 40's neutral result and its picture check therefore measured the serial replay twice.

A list boundary is a safe place to split. It is already a slice boundary: `vk_frame_check` submits between draws once a
millisecond, the per-slot kept state resets on the new command buffer, and the channel copy carries the register state
across. The lookup now falls back to the middle top-level list at op 0 when it finds no render-target op, so the split
replays the frame's first half on the real channel, copies the channel and the host, and replays the second half on the
copy.

The first chunk is submitted at the split through `Renderer.replay_split_submit` (`gpu/renderer.h`,
`gpu/vk/renderer.c`): `vkr_replay_split_submit` takes `vk_lock`, calls `vk_submit` and returns `vk_last_submit()`. The
GPU can run the first chunk while the CPU records the second, and the value is what a worker's second chunk will wait
on. The frame's present submission then carries the second chunk and the present blit, so the order stays serial and
correct.

Still off by default and neutral: at the unit 40 script, two 75 second village runs gave 42.5 to 44.3 FPS with the flag
on and 3297 frames, against 43.0 to 44.1 and 3290 off, with `faults=0`, `dropped=0`, `missing=0` and `shown=1`. The
draws and methods per frame match the serial replay. At 1600 presents two serial runs differ by 0.31 and 0.56, two
split runs by 1.30, and split against serial by 0.76 to 1.83, inside the split runs' own timing variance.

The next unit is still the thread: bind `(g_cur + VK_FRAMES - 1) % VK_FRAMES` and `vk_rec_worker_bind` on a worker,
replay the second half with the copied channel and host, and submit it after `g_parallel_split_submit` (the value this
unit returns) and waiting on it. The present blit must then wait on the worker's value, which is the ordering piece
this unit sets up.

## Unit 44

The submission order the worker needs is now in place and exercised without the thread. `vk_replay_submit`
(`gpu/vk/cmd.c`) submits the commands recorded since the split in the calling thread's bound frame slot through
`vk_frame_slot`, waits for the first chunk's split value and signals the next timeline value. It does not recycle a
slot or land results, because the frame lifecycle stays the GPU thread's. `submit` reserves its timeline value with
`__atomic_add_fetch` and reads its slot through `vk_frame_slot`, so a worker's recorder thread and the GPU thread can
both submit. A new `vk_submit_wait_after` adds a timeline wait to the next submission, and
`Renderer.replay_tail_submit` plus `Renderer.replay_present_wait` (`gpu/renderer.h`, `gpu/vk/renderer.c`) let
`frame_replay_lists` submit the tail after `g_parallel_split_submit` and make the present wait on the tail's value. The
present is now ordered after the tail's own value, not only by the order two recorder threads happened to call
`vkQueueSubmit2`.

The tail still records in the GPU thread's slot and runs on the GPU thread, so this is serial and off by default. The
next unit is the thread itself: bind the worker's slot and recorder, replay the second half with the copied channel and
host, and call `vk_replay_submit` there. The open piece then is the worker's frame slot: the other `VK_FRAMES` slot
holds the previous frame's in-flight work and is not fresh, so that unit must wait for and recycle it at the split, or
give the second chunk a command pool of its own.

Verified: `ctest` 294/294 (5 skipped). A 75 second village run flag off gave 42.8 to 43.8 FPS and `frame_ms` medians
22.72 to 23.02, and one flag on 41.7 to 43.6 and medians 22.95 to 23.24, both with `faults=0`, `dropped=0`,
`missing=0` and `shown=1`, and draws and methods within the per-frame variation. At 1600 presents two serial runs differ
by 1.02 and two split runs by 1.35, and split against serial by 0.77 to 1.99, inside the split runs' own timing
variance.

## Unit 45

The tail's ordering is now the timeline's for every submission it makes, not only its last. Unit 43 submits the first
chunk at the split and unit 44 gives the tail's final submission a wait on that value, but the tail is recorded in
1 ms slices (`vk_frame_check`), and a slice called `submit` without any wait. With one recorder they are already
ordered by the ring, but a worker's recorder is its own ring and `g_submit_m` only serializes the queue calls, so the
tail's first slice could reach the GPU first. `vk_replay_wait_split` (`gpu/vk/cmd.c`) sets a thread local value the
next `submit` waits on, and `Renderer.replay_tail_begin` (`gpu/renderer.h`, `gpu/vk/renderer.c`) makes
`frame_replay_lists` set it right after the split submit. `vk_replay_submit` clears it because it waits on the split
value itself.

`vk_frame_check` also reads the recording thread's `vk_frame_slot` slot instead of `g_cur`, so a worker checks the
slot it records, and only the GPU thread advances the frame at a limit. A bound worker submits a slice at the limit
instead of rotating `g_cur`, and it does not land results. Nothing binds a worker yet, so the run is serial and
neutral: a 75 second village run flag off gave 43.9 to 44.8 FPS steady and 3308 frames, and one flag on 43.9 to 44.9
and 3325, both with `faults=0`, `dropped=0`, `missing=0` and `shown=1`, about 1891 draws and 5337 methods a frame. At
1600 presents two split runs differ by 0.56 and split against serial by 1.13 and 1.32.

The next unit is the thread itself: bind the other slot and its recorder on a worker, recycle that slot at the split
before it records (its `last`/`hold` values are the previous frame's in-flight work), replay the second half with the
copied channel and host, and submit through `vk_replay_submit`. The tail begin hook already runs on the recording
thread, so the worker calls it there.

## Unit 46

The worker's frame slot cannot simply be the other `VK_FRAMES` slot. Recycling it at the split (its `last` and `hold`,
then its command and descriptor pools and rings) and recording the tail there crashed the driver, and later lost the
device or stalled the GPU. The attempt exposed a real recorder bug first: the recorder's current command buffer was one
field (`Rec.cb`), and the release and guest threads share the GPU thread's recorder because they never bind one of their
own. Their submission on the frame's slot hid the tail's command buffer, so the next command went to the driver directly
with a stand-in descriptor set. The field is now per frame slot (`arceus-recorder-slot-cb`): `vk_rec_begin` takes the
slot, `rec_on` and `vk_rec_direct` accept any of them, and `vk_rec_submit` clears the one that matches.

Even with that fixed, the slot reuse is not safe. The other slot holds the previous frame's in-flight work, its rings
may still be read by the frame that recycles it, and the release thread submits the frame's own slot while the tail
records the other. A stalled run showed the frame's presentation submission waiting on the swapchain acquire semaphore
that never completed. The next step is the pool of its own that the open question names, a command pool, rings and
descriptor pools for the second chunk that are not the previous frame's (or a third slot), not the reuse of the other
`VK_FRAMES` slot. That is a new subsystem.

## Unit 47

The second chunk starts with a slot of its own, the third slot the open question named. `VK_SLOTS` is `VK_FRAMES + 1`
(`gpu/vk/vk.h`), and slot `VK_FRAMES` owns a `Frame`: its command pool, staging and output rings, descriptor pools, dead
list and recorder set pools. Every per-slot array takes `VK_SLOTS`: `g_fr` and `g_cb_begun` (`gpu/vk/cmd.c`), the
recorder's `Rec.cb` and `RecPools` and the per-slot set count (`gpu/vk/record.c`), the open pass `g_rp_s` and the
kept-draw state `g_dyn_s` (`gpu/vk/render.c`) and the GPU pass table's query pools (`gpu/vk/gpuprof.c`).
`frame_recycle` frees and resets a slot the same way for all of them, but it reports only the frames in flight to
`vk_gpuprof_frame_done` and to PERF-25's `g_freed`, because the tail slot is not a frame. New `vk_replay_slot_begin`
marks the tail slot fresh and binds it on the calling thread, so the first `vk_cmd` waits for its previous use and
frees its rings, and `vk_replay_slot_end` (or `vk_frame_slot_unbind`) follows `g_cur` again, so the present records in
the frame's slot.

Nothing binds the tail slot yet. At the unit 40 script, 75 second village runs gave 3296 frames without
`SNX_ARCEUS_PARALLEL_REPLAY` and 3295 with it, both `faults=0`, `dropped=0`, `missing=0` and `shown=1`, about 1891
draws and 5312 methods a frame at 43.6 to 44.1 FPS, `frame_ms` medians 22.52 and 22.63, and `ctest` 294/294 (5
skipped).

The next unit records the tail in this slot on the GPU thread and unbinds it after its submission, still serial, so the
picture checks the slot's lifecycle without the thread. Two lifetimes need the check there: the tail's rings can hold
results a later frame reads, which `vk_frame_hold` protects for a frame slot and must also protect for the tail slot,
and the present must record in `g_cur` after `vk_replay_slot_end`. The worker thread then only binds the recorder too.

## Unit 48

The tail slot's lifetime is defined before anything records in it, and the bind attempt that found the limit is
recorded here rather than landed. Two rules now hold for the tail slot. `vk_frame_hold` sets the tail slot's `hold`
besides the previous frame's, because this frame can read the tail's output too and the next tail must not recycle it
under the reader. And `frame_recycle` waits for every submission already reserved (`g_gval`) when the slot is the tail
slot, because the tail records after this frame's split and after the frame before ended with its present, so either
can still read its rings past the tail's own last submission. Nothing binds the slot yet, so both rules are dormant
and the game is unchanged.

The bind was tried and reverted. With `vkr_replay_tail_begin` calling `vk_replay_slot_begin` and
`vkr_replay_tail_submit` calling `vk_replay_slot_end`, the game hangs at the first complex village frame (about present
650, just after the 246 ms load frame with 406 texture uploads). A graphics submission is handed to `vkQueueSubmit2` and
never completes while carrying no semaphore wait, the release thread waits for the next timeline value, the game thread
holds `vk_lock` waiting for that release's gate, and so the GPU thread blocks on `vk_lock`. Some runs instead lose the
device to a TDR at the same frame. The failure moves between the tail slot and a frame slot from run to run. Ruled out
as causes: leaving the tail's output ring unreset (same hang), the tail-slot hold, the late recycle, the validation
layer (it reported no invalid command, only benign SPIR-V and fragment-output notices), and the recorder thread (it
reaches the top of its loop with its ring drained). The difference from units 43 to 47, which recorded the same
commands in the frame slot, is the tail slot's own command pool, rings, descriptor pools and recorder set pools.

Verified as it stands: `ctest` 294/294 (5 skipped) and 75 second village runs of 3318 frames without
`SNX_ARCEUS_PARALLEL_REPLAY` and 3310 with it, both `faults=0`, `dropped=0`, `missing=0`, `shown=1`, about 1,138,000
draws over 600 presents, 44.5 and 43.9 FPS, `frame_ms` medians 22.20 and 22.43.

## Unit 49

The tail now records in its own slot on the GPU thread. The bind that unit 48 could not land works once the actual
cause of the hang is fixed: it was not the tail slot's command pool, rings, descriptor pools or recorder set pools, but
the occlusion-query result copy.

A `vkCmdCopyQueryPoolResults` with `VK_QUERY_RESULT_WAIT_BIT` (`vk_query_flush`, `gpu/vk/query.c`) waits on the GPU
until every query in its range has ended. The query state was one global ring: `g_q.next` counts the segments begun,
`g_q.open` is the last one, and any submission copied all segments not copied yet. With one recording slot that was
sound, because a submission's `vk_render_end` closed the open pass and its query before the copy, whichever thread
submitted. With the tail in a second slot, the first chunk is recorded in the frame slot and the tail in slot
`VK_FRAMES`. A submission on the frame slot (the release or guest thread, or a `vk_frame_check` slice) then copied the
tail's segments while their `CmdBeginQuery`/`CmdEndQuery` were still being recorded in the tail slot's command buffer,
and the wait never ended. The submission that hung carried no semaphore wait, the release thread waited for the next
timeline value, the game thread held `vk_lock` for its gate and the GPU thread blocked on `vk_lock`. Some runs lost the
device to a TDR. The stuck submission moved between the tail slot and a frame slot because it is whichever slot copied
the other's open range. A command-buffer trace of the stuck submission showed exactly `CmdCopyQueryPoolResults` and
`CmdResetQueryPool` after a `CmdBeginQuery`/`CmdEndQuery` pair, which named the mechanism.

The fix makes the copy the recording slot's. `g_q.owner` records the frame slot that recorded the segments not copied
yet, set when a range begins in `vk_query_draw`. `vk_query_flush` copies the range only on that slot and returns at
once on any other, whose own submission copies it. `vk_query_report` and `vk_query_room` run inside the recording
slot's commands, so they still copy. Only the interleaved submissions defer. The bind is landed: `vkr_replay_tail_begin`
calls `vk_replay_slot_begin` and `vkr_replay_tail_submit` calls `vk_replay_slot_end`.

Verified: `ctest` 294/294 (5 skipped), including a new `vulkan_query` case that checks a range is left to its owner
slot and copied by it. At the unit 40 script, 75 second village runs gave 3151 frames without
`SNX_ARCEUS_PARALLEL_REPLAY` and 3164 with it, both `faults=0`, `dropped=0`, `missing=0`, `shown=1`, about 1893 to 1904
draws a frame, 42.2 and 42.3 FPS. The final shots' mean absolute difference is 0.14. The tail still records and submits
on the GPU thread, so the frame rate is unchanged. The next step is the worker thread's recorder and thread, which still
needs the user's go-ahead.

## Unit 50

Stage 1 closes here. The worker thread was built and tried, the tail slot's last needless wait is removed, and the
measurements say the two-thread replay cannot shorten the frame even when it runs.

The tail slot's recycle waited for every submission already reserved (`g_gval`, unit 48) besides its own last and its
reader hold. On the flag-on path that was 2.278 ms a frame of `tl_recycle`, against 0.018 ms for the frame slots of the
same run. The guard was not holding back a reader. `frame_recycle` now waits only `f->last` and `f->hold`, and the same
75 second run put `tl_recycle` at 0.041 ms. The frame did not move: `start_end` stayed at 27.949 against 27.895 ms and
the 2.3 ms came back as the GPU tail (`tail_done` 2.481 against 1.122 ms). A frame is the first chunk's recording, the
second chunk's, and the GPU's last slice. Where the tail's recycle waits does not change that sum.

The worker was tried as units 42 to 45 describe it. A new `Renderer.replay_worker_bind` gave the worker its own recorder
(`vk_rec_worker_bind`), the GPU thread posted the tail with the copied channel and host, the worker bound the tail slot
and replayed it, and its `vk_replay_submit` waited on the split's value. It produced the correct draws and retired
frames, and it stopped between 3.4 and 12 seconds into a village run, at different frames in different runs, with two
releases queued and a graphics submission that never completed on the GPU (the stall report's 120 of 121). The stuck
submission moved between runs and was usually the tail. That failure was not solved in this session's budget.

Even fixed, the worker cannot shorten the frame, and that is the point of the unit. The second chunk needs the channel
state after the first chunk, the register file and the host bind tables both, and that state is produced by the first
chunk's own replay. The two chunks are one chain, so two threads record them one after the other. The GPU thread has
nothing else to record meanwhile, because the guest waits at `nvnSyncWait` for this frame's syncpoint, which follows the
tail. What two threads can overlap is the CPU's recording with the GPU's execution, and the 1 ms slice submissions
already do that. Halving the frame needs a recording half as long, which is a cheaper per-op translation, or a break in
the chain at a frame boundary that this game does not offer, not a second thread on the same chain.

Verified: `ctest` 294/294 (5 skipped). At the unit 40 script, 75 second village runs gave 43.3 FPS without
`SNX_ARCEUS_PARALLEL_REPLAY` and 43.1 to 43.6 with it, both `faults=0`, `dropped=0`, `missing=0`, `shown=1`, about 1887
draws a frame. The final shots' mean absolute difference is 0.26 between the flag on and off, and 0.27 against unit 49's
flag-off shot. The worker code and its diagnostics were reverted. The `frame_recycle` change stays, off by default like
the rest of the parallel path.
