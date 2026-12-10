<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
<!-- Copyright 2026 the NXAevora contributors -->

# A buffer lookup worker for the replay

The buffer lookup is the largest host cost left on the GPU thread: about 2.9 ms of the 21.6 ms steady village frame,
2.5 ms of it in the own and staged paths (`recorder-ring-kept-split.md`, "The buffer lookup, sized"). Slice 3.3b-c
closed moving the vertex, index and descriptor staging because `buf_get` (`buffer.c:3024`) owns one global cache under
`vk_lock` and records commands. This file designs the change the sizing justifies: keep the cache and every command on
the GPU thread, move only the host half of the lookup, the guest read and the content hash, to the prep worker, and
commit its result under a short lock. It is a plan, not a specification. No code is written until the user approves
slice 4.2, the measured layer.

It builds on `recorder-ring-kept-split.md` (3.3a, 3.3b-a, 3.3b-b and the buffer lookup's size),
`prep-worker-split.md`, `prep-worker-window.md`, `prep-worker-thread.md`, `recorder-ring-worker.md` and
`busy-time-analysis.md`.

## What the measurement says can move

A steady village frame calls `buf_get` 9,206 times. The pending path, a result bound in place or composed, is 0.44 ms
in 1,210 calls and reads the result tables the release thread mutates, so it stays serial. The own path is 1.62 ms,
almost all of it `own_same`: 1.48 ms in 1,904 calls, unchanged bytes the game writes again each frame, so a page record
cannot skip them and only the hash proves the content is the same. `own_made` (0.10 ms, 31 calls), `patch` (0.04 ms,
25 calls) and `owned` record the own-buffer commands, 0.13 ms together. The staged path is 0.86 ms and records no
command: a staged range is bound straight from the frame's staging ring. The fast hits are near zero.

So the own and staged paths are about 2.34 ms of host work with no command in them, and the commands are 0.13 ms. The
own buffer is still what makes a repeated lookup cheap: a worker cache that stages every stream every draw is the
opposite of the win (`busy-time-analysis.md`, "The vertex re-stage is the used bytes, not the window's tail" and "The
host memcpy is the vertex streams' staging"). The moved part is the read and the hash, not the own buffer.

## Why the 3.3b-c closure does not block this shape

3.3b-c closed a worker that called `vk_buf_get_input` itself. Such a worker needs `vk_lock`, which the GPU thread holds
across the draw while it waits for the job, the cycle slice 3.2 deadlocked in. It also calls `make_own_`
(`buffer.c:2799`), `buf_get_owned` (`buffer.c:2897`) and `patch_own`, which end the pass (`vk_render_end`) and record
copies and barriers, and `use` (`buffer.c:2662`) and `drop_own` (`buffer.c:2679`), which mutate the own list. None of
that is moved here. The worker only reads guest memory and hashes it. The GPU thread keeps `vk_lock`, the pass, the
own list and every command.

The one new lock is a cache mutex, not `vk_lock`. The GPU thread takes it for the cache fields and releases it before
it waits for the job and before it records a command. The worker takes it only to copy an entry's hash, page hashes and
own handle, and again to check them at the commit. A `vk_lock` holder waiting on the recorder's drain cannot be part of
a cycle through this lock, because no drain or recorder packet takes it.

## The split

The worker half, one range at a time:

1. find the entry by range and, under the cache mutex, copy its hash, `ph`/`phn` page hashes, `patched`, `own` and
   handle, and the write-tracking clock, then release the mutex. The range, not an entry pointer, keys the result: the
   cache array can move (`vb_new`).
2. read the range with `read_worker` (`buffer.c:2315`) or `read_untracked` (`buffer.c:1239`), never an ownership
   landing, which would take the producer lock the GPU thread holds while it waits (3.3b-b).
3. hash it page by page with `hash_pages` (`buffer.c:3006`) into local page hashes, using the copied clean pages.
4. for a range the GPU thread found not own, copy the bytes into the staging span the GPU thread pre-allocated in
   producer 1's output ring, as `vk_buf_xfb_stage` does today (`buffer.c:2332`, `draw_prep.c`). The worker allocates
   nothing, so the ring cursor stays the GPU thread's.
5. take the mutex again, re-find the entry and return `same` only if the entry's hash, own flag and patch stamp are
   those copied in step 1. Otherwise return `changed`.

The GPU thread half:

- the pending and owned checks (`gfx_gpu_src`, `gfx_composed`, `vk_compute_gpu_src`, `range_owned`) and the
  `mem_pending`/`range_owned` gate stay exactly where `vk_buf_xfb_worker_ok` (`buffer.c:2301`) has them, before the
  post. A range with a pending result or GPU-owned bytes goes down the serial path unchanged.
- on `same`, `use(i, buf, off)` and the existing handle. No command.
- on `changed`, the existing `make_own` or patch or staging path, with the worker's hash and page hashes, using the
  staged span. The 0.13 ms of commands stays here.
- the entry's `epoch`, `gw`, `wseen`, `hash` and page hashes are committed only after the re-check, on the GPU thread.

## The seam and the job

The draw's buffer lookups are its vertex streams (`render.c:3654` to `3663`), its index (`render.c:3874`) and the
constant and shader ranges the descriptor gathering reads. One job per draw carries the list of ranges, each with the
staging span when the range is not own. The GPU thread posts it at the start of the draw's setup and does the
lookup-free work, the kept decision, the pipeline lookup and the pass setup, while the worker runs. It waits for the
job before the first bind that needs a handle, then commits and records in op order. The existing one-job queue, thread
and wait in `draw_prep.c` are reused, and the 3.3b-b transform feedback ranges can travel in the same job.

The phase boundary is the rule: no lookup may run on the GPU thread between the post and the wait for a range in the
job, so the worker and the GPU thread never hash the same entry at the same time. A late lookup that is not in the job
takes the cache mutex and is safe, and the worker's re-check at the commit catches a range that changed meanwhile.

## Ordering

The guest-write ordering is the one slice 1.5 and 3.3b-b already use. The worker reads guest bytes only between the
existing deferred-flush points (`r3d_pending_flush`), the GPU thread drains posted jobs before a flush and before
`vk_rec_sync`, and the write clock is taken before the read so a later guest write shows dirty at the next lookup. The
pending and owned question is answered on the GPU thread before the post, so the worker can never land a result or wait
for the device. A submit that moves the submit number under the job is caught by the existing retry
(`setup_frame != vk_submit_number()`), and the GPU thread re-posts the draw.

## Slices and exits

- 4.1, the identity split. Add the cache mutex, the range-keyed result and the host half as a function, still called
  from `buf_get` on the GPU thread. No worker and no setting change. Exit: the frames, the draws and the picture are
  the same, `faults=0`, `dropped=0`, `missing=0`, `shown=1`, `ctest`. This proves the split before a thread exists,
  the same shape as 3.3a and 3.3b-a.
- 4.2, the worker. New default-off setting `nvn_buf_worker`. The draw posts its range list and waits before the bind,
  the worker hashes and stages, the GPU thread commits and records. Exit: the steady frame below 21.1 ms, the task's
  47 FPS exit, or the slice is reverted and recorded. The 3.3b-b layer won 0.42 to 0.74 ms of the median, so the
  target needs this layer to hide more than that.
- 4.3, only if 4.2 wins and the commit or the staging ring is the next cost: partition the upload ring per producer so
  the worker stages directly, or move the descriptor gathering now that the handles are off the GPU thread.

A slice that does not move the frame is reverted to the last good commit, as stage 2 and slice 3.2 were. The settings
default to the serial path.

## Size, risk and rollback

This is a new runtime layer of more than 300 lines over two or three sessions. The user approves 4.2, the measured
layer, before its code. 4.1 is a docs-and-identity unit that can follow the approval.

- The first risk is correctness of the hash commit: a range committed as `same` whose bytes changed, or a staged span
  read after its ring moved. The re-check, the range key, the pre-allocated span and the drain before a flush are the
  guards. The picture guards are `faults=0`, the draw counts and a PPM check, and this model cannot read images, so a
  rendering-affecting change also needs the user's look at a shot.
- The second risk is that the worker is not scheduled during the GPU thread's short windows, the stage-2 loss. The
  3.3b-b measurement is the evidence that one job per draw can overlap. The exit is the frame, not the queue's depth.
- The third risk is lock contention if the GPU thread needs the cache mutex during the wait. The phase boundary and
  the release before every command keep the critical sections short; if they still serialize, 4.3 partitions the cache
  per producer, the shape the 3.3b-c record named.
- Rollback is one revert per slice, and the setting's default is the current path.

## The decision

The alternative is to close the task at the plateau: about 21.6 ms and 45 to 46 FPS on this tree. The load stutter is
the game's own streaming and is closed (`stutter-analysis.md`). The user chooses whether to fund this layer.

## Files

`engine/src/nx/gpu/vk/buffer.c` (the split, the cache mutex and the commit), `engine/src/nx/gpu/vk/draw_prep.c` (the
job's range list and the staging spans), `engine/src/nx/gpu/vk/render.c` (the post and the wait at the draw's setup),
`engine/src/nx/gpu/vk/renderer.c` (the dispatch and the fallback), `engine/src/nx/gpu/vk/cmd.c` (the producer 1 output
span) and `engine/src/nx/runtime/settings.txt` (`nvn_buf_worker`). No file in `record.c` changes, because no worker
packet is recorded.

## Licenses

NXAevora is GPL-3.0-or-later. The worker and the split are our own code. The Zelda ports are read as architecture, not
ported. Atmosphere is GPL-2.0-only: read, never port.

## 4.1, built

The identity split landed as `BufRead` and `buf_read_host` in `buffer.c`, with the cache mutex `g_vb_lock`, and
`buf_get` now calls it for the slow path's read and hash. The helper keys the result by the range, snapshots the entry
under the mutex, reads with `guest_bytes` (the GPU thread still owns the read in 4.1), hashes page by page with the
snapshot's clean page hashes, and re-finds the entry to commit the page hashes only when its hash, own flag and patch
stamp are those it snapshotted. The staging allocation, the patch and own commands and every entry decision stay in
`buf_get`, so the unit is identity. `vulkan_sample.py` now extracts the helper into its compiled sample and stubs the
mutex.

Two 90 s village runs with and without the change: off 4013 presents, steady `frame_ms` medians 21.947, 22.070 and
22.180 with `gpu_ms` 18.234, 18.347 and 18.459; on 4012, medians 21.956, 22.005 and 22.025 with `gpu_ms` 18.105,
18.194 and 18.299. Draws 1,135,326 to 1,138,301 a window off against 1,135,262 to 1,138,321 on, every run `faults=0`,
`dropped=0`, `missing=0`, `shown=1`, and the end shots 0.20 mean absolute apart (1.94 between two on-runs). A first on
run under a warmer machine gave 3880 presents and medians 22.098 to 22.367, so a second confirmed the identity. `ctest`
294/294 (5 skipped). This proves the split before a thread exists. 4.2, the worker behind `nvn_buf_worker`, is the next
unit and still needs the user's go-ahead.
