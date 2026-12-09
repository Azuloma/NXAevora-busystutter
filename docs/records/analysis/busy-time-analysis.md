<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
<!-- Copyright 2026 the NXAevora contributors -->

# CPU busy time on an AVX2-only CPU

Subject: why the recompiled game stays at about 26 FPS with 2.1 cores busy in Jubilife Village, and where the time
goes. Machine: i5-12400F (6 cores, 12 threads, 2.5 GHz base), Windows 11, Vulkan. Build `fca0c705`. Scene and script:
the `game-run` skill's village baseline (`--seconds=50`, A at 7, 11, 15, 19 s), `nvn_measure=1`, no profiler.

This CPU has AVX2 and BMI1 but **no AVX-512BW**. The runtime chooses its storage-result landing pass once at start
(`landing_masked_supported`, `landing_avx2_supported`, `main.c`). The start line says which:

    perf-landing: on (level 3), storage results land with 32-byte run masks (AVX2)

So the AVX-512BW masked store, the fastest pass, never runs here. Every storage result lands through the AVX2 run
finder `runs_in_avx2` (`engine/src/nx/gpu/vk/landing.c`) and per-run `memcpy`/`gmem_write` (`landing_put`,
`engine/src/nx/gpu/vk/writeback.c`).

## The eight play-set switches, one off at a time

Each level was turned off on its own, the play set otherwise on. Frames a second are the median of the last five 5 s
windows (25 to 50 s, village stable). Baseline is the same method with the play set fully on.

| Switch | Level when off | FPS | Against baseline |
| --- | --- | --- | --- |
| (baseline, all on) | - | 26.5 to 27.0 | - |
| `SNX_ARCEUS_PERF_INPLACE` | 0 | 23.7 to 24.1 | -10% |
| `SNX_ARCEUS_PERF_SAMPLE` | 0 | 24.4 to 24.8 | -8% |
| `SNX_ARCEUS_PERF_REPLAY` | 0 | 24.6 to 25.1 | -6% |
| `SNX_ARCEUS_PERF_COMPARE` | 0 | 25.3 to 26.1 | -3% |
| `SNX_ARCEUS_PERF_LANDING` | 0 | 25.9 to 26.2 | -3% |
| `SNX_ARCEUS_PERF_QUERY` | 0 | 26.0 to 26.3 | -2% |
| `SNX_ARCEUS_PERF_SCAN` | 0 | 26.2 to 26.9 | about 0 |
| `SNX_ARCEUS_PERF_STORAGE` | 0 | 26.2 to 26.6 | about 0 |

Reading: every level helps, none is a pessimization, so flipping a switch is not the fix. The largest single lever is
`INPLACE` (a read binds a pending result in place instead of landing it), then `SAMPLE` (a full check takes no sampled
hash under write tracking) and `REPLAY`. That is the same shape as the profile: the cost is the storage-result landing
and the replay, not the command-list scans.

## The profile, symbolized

`profile.txt` of the 90 s `SNX_ARCEUS_PROFILE=1` run, top runtime functions on the GPU thread (`llvm-symbolizer` on
`0x140000000 + offset`):

| Share | Function | File |
| --- | --- | --- |
| 6.22% | `runs_in_avx2` | `gpu/vk/landing.c` |
| 5.24% | `XXH3_hashLong_internal_loop` | `vk_hash`, buffer and surface change checks |
| 4.25% | `landing_put` | `gpu/vk/writeback.c` (`memcpy`/`gmem_write` of a run) |
| 4.25% | `render_draw` | `gpu/vk/render.c` |
| 3.27% | `vk_buf_frame_land_one` | `gpu/vk/buffer.c` |
| 2.59% | `desc_set_cached` | `gpu/vk/render.c` |
| 1.63% | `bind_word` | `gpu/nvn/nvn_params.c` |
| 1.17% | `pend_hit` | `gpu/vk/pending_pages.c` |
| 1.27% | `replay_host_draw_sent` | `gpu/nvn/nvn_native.c` |
| 1.12% | `mem_mapped_run` | `memory/mem.c` |

The GPU thread is 82% busy, of which runtime 58% and host 27% (`memcpy` in ucrtbase, `vk_lock` in ntdll). `nvn_measure`
says the release/GPU path lands about 1000 storage results (3.3 MB) a frame, and `perf-times` counts about 17k changed
runs a frame, so the landing is many small copies, not a few large ones. The guest main thread spends 31 ms of its
38 ms frame in `nvnSyncWait` (9.2 ms a call, about two calls a frame), waiting for that landing; the GPU's own passes
are 1.4 to 7.7 ms.

`runs_in_avx2` moves about 1.4 GB/s effective, far below a vectorized compare. It is not bandwidth bound: it is the
per-run overhead (bit-scan transition, `run_byte`, a `memcpy` a run) plus three cold loads a 32-byte block (`res`, the
staging copy; `org`, the snapshot; `cur`, guest memory).

## Reading

The frame is CPU bound on the release/GPU thread and on the landing that reads a buffer the GPU wrote, not on the GPU.
On a CPU with AVX-512BW the same landing is one 64-byte masked store a step; here it is the AVX2 run finder plus a
copy a run. The gap between the two passes is the mechanism. The reference measurement in
`docs/build/runtime-changes.md` (`arceus-vklock-hold`) ran the masked pass on an AVX-512 machine; this CPU cannot, so it
uses the run pass for every result. The landing is also the largest runtime cost here, so it is where a fix pays most.

## The 32-byte block pass

The run pass found the landed runs and copied each with a `memcpy`. A first measurement of the page tests above
(`SNX_ARCEUS_PERF_PROBES=1`, same scene) said only 31% of the result bytes have no CPU write, no other GPU-side
write and no composed result on their page (`964 of 3082 KB a frame`). Candidate 2 (`land every byte where res !=
org without reading cur`) would therefore skip the guest read for at most that third, while its two page checks run
for every result, so it cannot pay. The copy, not the read, is the cost.

The block pass instead writes straight into the guest host pointer 32 bytes a block: a block with all 32 bytes
landing is one 32-byte store, a partial block stores its landed 8-byte words whole and the rest byte by byte, and no
byte that does not land is written. It keeps the run pass for results without a host pointer. At the same load, the
write step fell from 7.65 ms to 5.88 ms a frame (`SNX_ARCEUS_PERF_TIMES=1`), and three pairs of 50 s runs gave 27.5
to 28.4 FPS against 26.3 to 27.2 before. The change is recorded in `docs/build/runtime-changes.md`
(`arceus-landing-blocks`).

## The byte-masked partial block

The block pass still spent most of its time on the partial blocks. Three probes on the new exe, same scene, 50 s,
`SNX_ARCEUS_PERF_TIMES=1`:

| Landing | Write step | Note |
| --- | --- | --- |
| block pass, word loop (5.24 ms baseline) | 5.24 ms | correct |
| `land = diff`, no `cur` read | 5.03 ms | the `cur` load is not the cost |
| any landed byte stores the whole block | 1.72 ms | wrong bytes, but shows the ceiling |
| whole result `memcpy` | 1.61 ms | one load stream and one store stream |

The word loop's data-dependent branches are the cost: a branch and a byte store for each landed byte, on about 35k
partial blocks a frame. A first attempt to move each contiguous run with the widest store (8/4/2/1 bytes) did not help
(write 5.30 ms), because it still branched per run. The fix uses two byte-granular masked stores a partial block
(`_mm_maskmoveu_si128`, SSE2 MASKMOVDQU) with a mask built from the landed bits, so no landed byte runs through a
branch and no byte that does not land is written. The write step fell to 2.48 ms, close to the incorrect full-store
ceiling, and three 50 s runs gave 30.0-30.2 FPS against 27.5-28.4. The function's profiled share fell from 13.0% to
5.5% of the GPU thread. The change is recorded in `docs/build/runtime-changes.md` (`arceus-landing-masked`).

## The staged entry across submissions

The next cost was the buffer change check (`buf_get` in `engine/src/nx/gpu/vk/buffer.c`). A cache entry that has no
buffer of its own is staged into the frame's ring, and the ring lives until the frame recycles. The entry was still
checked against `vk_submit_number()` and was re-staged at every submission (about 40 in a frame), though its staged
bytes were still valid. A probe run (`SNX_ARCEUS_PERF_PROBES=1`, 60 s, village) put 1936 staged lookups (5.8 MB) and
22.9 MB of XXH3 in the two change-check sites a frame.

The entry now checks `vk_frame_id()`, and the written check (`written_since_gva`) runs for a staged entry too, as it
did for an own buffer. An unchanged staged range is used again within the frame, and a write since it was staged
still sends it to the slow path. The same probe after the change: 1557 staged lookups (3.7 MB), and 19.1 MB hashed a
frame. Three 50 s runs at the same script gave 30.6-30.8 FPS against 30.0-30.2 before. The change is recorded in
`docs/build/runtime-changes.md` (`arceus-staged-frame-validity`).

## The write hook without the lock

The GPU thread runs `vkr_before_write` for every guest write it makes to memory (the constant uploads before a
draw, the ProcessData copies). The probe (`SNX_ARCEUS_PERF_PROBES=1`) counted **6448 calls a frame and 6425 that met
nothing pending** over their bytes, and every call took `vk_lock`. The lock is held by the release thread while it
lands a frame, so the GPU thread waited there: its contended takes (the hook and the draw) were 4.8 to 5.5 ms a
frame, and the release thread waited again while the GPU thread held it. The check itself is cheap (a lookup in the
pending-page tables), so the wait, not the work, was the cost.

The hook now answers a write that meets nothing without the lock, on the GPU thread only. `g_gfx_img_any` is already
a flag. `pend_hit(&g_pend_any, ...)` covers queued releases, storage results and compute results together, and
`vk_rt_pages_hit` covers render targets. Reading the tables without the lock is safe on this thread: it adds the
storage and compute results itself, and a landing removes a page only after it has written guest memory, so a miss is
a finished landing. A release page used to be removed from `g_rpages` before its payload write (`release_through` in
`release.c`); it is now removed after `perform`, so during that write the page stays counted and the hook takes the
lock. A write that does meet something, a size 0 (whole) call, a storage image pending anywhere, or another thread
still goes through the lock as before.

After the change the probe counted 6526 calls a frame, **6505 answered without the lock** and 20.7 that met a
release. Three 50 s runs at the same script gave **31.1-32.0 FPS** against 30.6-30.8 before. The profile still
shows the landing first (`stores_in_avx2` 5.7%), then `XXH3_hashLong_internal_loop` (4.5%), the top `vk_lock` caller
(4.4 ms a frame, now all in `vkr_draw` and the landing) and `render_draw` (4.2%).

## The release landing without a handoff

The release thread's landing used to give `vk_lock` to a waiting thread between two results, through the
`vk_lock_handoff` condition-variable handshake. That was added (`arceus-vklock-hold`) to hide the landing behind the
GPU thread's recording, and it did at the load and code of that time. The probe now shows the other side of it: the
release thread's landing is one lock hold that keeps losing the lock and waiting to take it back, and the guest waits
for that landing at its sync point.

At the same village load, `SNX_ARCEUS_PERF_PROBES=1` and `=PERF_TIMES=1`, the release thread's contended takes were
88.0 calls and 13.4 ms a frame, and the GPU thread's 120 calls and 5.5 ms. Every GPU take made the release wait for
the whole take to finish before it could land the next result, and every yield cost a condition-variable round trip.
The landing is now the AVX2 masked store and most GPU-thread writes no longer take the lock (`arceus-write-hook-unlocked`),
so the overlap the handoff buys is smaller than its cost.

The runtime now lands the release thread's results in one hold, like `frame_recycle`, `submit`, `vk_finish` and
`vk_land_through`. `vk_land_through_release`, `vk_lock_handoff` and the contended-take counter go. The probe after the
change: the release thread's contended takes are 19.3 calls and 2.0 ms a frame, the GPU thread's 51 calls and 7.3 ms,
for 9.3 ms of contended lock waits a frame against 18.9 ms before. The GPU thread waits once for the hold instead of
many short waits, and the release lands without being interrupted. Three 50 s runs at the same script gave
**33.2-34.0 FPS** against 31.9-32.6 before, and the 60 s probe 25.7-26.1 against 23.7-24.0.

## The landing's run scan, tried twice

The release hold is 5.2 to 5.5 ms a frame and the GPU thread waits on it. `perf-captures` splits the hold: the write
step is 2.83 to 2.87 ms, then `out_changed_runs` (buffer.c) is about 1.0 ms, the page walk 0.15 ms and the rebase walk
0.17 ms. `out_changed_runs` reads the result again, its words compared with `landing_differs`, after the AVX2 store
pass already read the same bytes and computed exactly those changed bytes. Merging the two was tried twice and both
were measured and rejected.

- The AVX2 store pass handed out the changed runs it already had (`landing_stores_chg`). The scan fell from 1.01 to
  0.02 ms, but the write step rose from 2.87 to 4.48 ms, so the two together rose from 3.88 to 4.50 ms, and the probe
  fell from 25.7-26.1 to 24.5-24.7 FPS. The per-block run building in the target pass was not free. A first version
  with byte-granular runs split each changed word into up to four runs (526k changed runs a frame against 21k) and
  fell to 18.5-22 FPS.
- `out_changed_runs` found its words 32 bytes a step with the same AVX2 compare (`landing_changed_words`, landing.c).
  The scan fell from 1.01 to 0.74 ms and the write step did not move, but two 50 s runs gave the same `frames=` total
  as the committed exe (1830 and 1833 against 1832 and 1833). The 0.27 ms is below the frame's noise.

Reading: the write step is 2.83 ms a frame for 3.3 MB, against a plain warm copy of the same bytes at 0.10 ms. The
masked store does the work the rule asks, no byte that does not land is written, so the step is at that ceiling and
the extra pass is not the lever. The run scan is small and the merge does not pay.

## The landing gate

The release thread holds `vk_lock` while it lands a frame, and the GPU thread waits on it: the probe put the GPU
thread's contended takes at about 7 ms a frame, mostly while the release was in a graphics landing. The store is 2.8 ms
of that hold and writes guest memory directly, so the GPU thread could record while it runs if it did not take the
lock. The lock does more than guard the result tables: the GPU thread reads guest memory to stage buffers (`buf_get`,
`copy_writable`, `gmem_read`), and the landing writes it, so they must not overlap.

The release thread now stores an AVX2 block landing without `vk_lock`. It publishes the bytes it is writing as the
current landing range, and a GPU-thread guest read or write that meets the range waits until the store is done, and so
does another landing that would write over it. The range is a single [address, address + size) because one result is
stored at a time, and a nested landing keeps the lock (only the release thread, holding it once, drops it). The gate
clears before the lock is taken again, so a GPU thread waiting on the gate while it holds the lock cannot deadlock with
the release thread. One ordering rule was needed and the host test caught it: a later result that lands while this one
is stored must already read the rebased original bytes, so the rebase of the frame's later results runs between the
write's prepare, whose render target flush may land a nested result, and the store. Moving the rebase before the whole
write made the test's level 0 and level 2 disagree on the results they rebased.

The result: the same 1021 results and 3.35 MB still land a frame. In Jubilife Village, 50 s runs at the same script gave
36.2-36.9 FPS (frames 1946-1968) against 33.6-34.2 (frames 1832-1833), and the 60 s probe 28.0-28.6 against 25.7-26.1.
The release thread's lock wait fell from 2.0 to 0.9 ms a frame and the guest's sync wait from 23.1 to 21.6 ms. The GPU
thread's contended take is about the same (5.6 ms), now mostly for the parts of the landing that still hold the lock
(the prepare and the post-store table work), not the store.

## The frame after the gate

The landing gate moved the frame from CPU bound to GPU bound. On the build `6c9117af` the fresh profile of the village
(60 s, the window from 50 to 60 s) puts `XXH3_hashLong_internal_loop` first (4.80% of the ticks), `render_draw` second
(4.17%), then `method_acts` (1.70%), `bind_word` (1.58%), `desc_set_cached` (1.42%), `mem_mapped_run` (1.31%),
`unlocked_note`, `write_pages_since` and `buf_get` (1.17% each) and `out_meets` (1.02%). The GPU thread is 71.2% busy
and waits 28.8%.

`nvn_measure` for that frame gives `guest_ms=3.039 gpu_ms=24.846 frame_ms median=28.297 p99=31.854 max=38.724`, so the
GPU work spans nearly the whole frame and the guest CPU is about 3 ms. The GPU pass table shows why the span is long:
over 353 frames it is `6.56 ms a frame in passes, 27.27 ms from the first pass to the last`. The rest of the span is
gap time, `10.82 ms` of it in buffer copies of 3.26 MB a frame, `2.45 ms` in image copies and `7.14 ms` in
barrier-only gaps.

The counts in that line are window totals, not per-frame values: the milliseconds and megabytes are divided by the
frame count and the counts were not. `28216` copies and `139947` barriers over 353 frames are about **80 copies and
396 barriers a frame**, and 3.26 MB over 80 copies is about 41 KB a command, not 117 bytes. The report now prints every
count a frame. A fresh 60 s run on the same source (`A6040EE4`, three windows) gives `74.4-76.2 copies a frame,
3.23 MB`, `396.8-397.3 barrier-only gaps a frame`, `333.1 passes a frame with 1.0 draw` on the 64x64 format-76 target
`0x43ac64000`, `10.48-10.61 ms` in buffer copy gaps and `7.03-7.07 ms` in barrier-only gaps.

The 3.23 MB and 75 commands a frame match the frame's storage results, not a guest copy stream: `wb_outputs=1021` and
`wb_bytes=3.35 MB` a frame, staged back by `vk_buf_host_barrier` (`buffer.c:899`) in up to 64 regions a command.
`perf-copies` reports no `dma` and no `owned_base` in the village, so the copies are the runtime's readback of the
landing data. The barrier-only gaps are the image transitions at the render pass boundaries (`vk_surf_use` in
`surface.c:137`, recorded through `cmd.c:741`). One 64x64 format-76 target takes 333 one-draw passes a frame, which is
about 69% of the frame's pass count and the largest single source of those boundaries.

Reading: at this point a CPU-side cut no longer buys a frame. A candidate that recomputed a landing's changed runs
only when a later composed result met its pages, so a landing with nothing to rebase skips the scan of its bytes, was
measured and reverted. Three 50 s runs gave the same frames as the committed build (1937, 1966, 1972 against 1946,
1968, 1978), and the probe took only 0.13 ms off the GPU thread's landing wait. The scan is needed for most landings,
and the frame is limited by the GPU command stream, not the GPU thread's CPU.

## The gaps across a submission

The pass table now also says which of its gaps lie across two submissions. A gap inside one submission is work the
runtime already queued, so the GPU is executing it. A gap across two can be the GPU waiting for the next submission
to be recorded, and that is the CPU's pacing, not the GPU's work.

The steady village (`d57eb535` plus the split, 60 s, three windows): `6.49-6.94 ms` a frame in passes and a
`25.86-26.10 ms` span. The copy gaps are `12.11-12.54 ms` a frame, of which **`9.48-9.93 ms` across a submission**
(11.0-11.4 gaps). The rest is the `2.46 ms` of image copies. The barrier-only gaps are `6.58-6.74 ms`, of which
**`5.88-6.05 ms` across a submission** (9.4-9.6 gaps). The 387 within-submission barriers are `0.70 ms` together.
So about `15.8 ms` of the `19.6 ms` of gap time is the GPU waiting between submissions. The `profile.txt` from the
same build has the GPU thread `71.8%` busy (runtime 56.8%, host 15.0%) and `28.2%` waiting, about `20 ms` of work a
frame against `6.5 ms` of GPU passes.

Reading: the frame is paced by the GPU thread's recording, not by the GPU. The thread records about 27 slices of
1 ms a frame (`perf-times` `sub_slice=27.1`), and the GPU runs each slice at once and waits for the next. The gap
time that "The frame after the gate" read as GPU work is mostly this wait, so the earlier "GPU bound" reading was
wrong. The 333 one-draw passes on the 64x64 format-76 target are real but not the cost: the pass census shows one
logical pass of six `64x64` `R16_SFLOAT` targets with 333 draws, and each draw captures transform feedback, which
Vulkan forbids inside a render pass, so `vk_render_end` ends the pass after each capture (`render.c`, the transform
feedback path). Those 333 restarts are within one submission and cost the `0.70 ms` of within-submission barriers.

## The recording's phases

A 60 s village with `SNX_ARCEUS_PERF_TIMES=1`, `SNX_ARCEUS_GPU_PROFILE=1` and `SNX_ARCEUS_PROFILE=1` (which cost
about 6 FPS between them) puts the steady window at `start_end=31.789 ms`, `period=34.892`, `end_post=3.105`,
`idle=2.888`, `sync_wait=21.392`, `release_hold=6.585` and `[vk_lock, which another thread holds]=6.308`. Its
`wb_outputs=1021.0` and `wb_bytes=3347372.0`. So of the 31.8 ms the GPU thread spends from a post to its syncpoint
increment, 6.6 ms run on the release thread under `vk_lock` and 6.3 ms are the GPU thread waiting for that lock. The
frame is still paced by the recording, and the lock wait is the largest single wait in it.

`perf-p29` names the `vk_hash` callers. Two `buf_get` sites in `buffer.c` do nearly all of it. The own-buffer hash
(`buffer.c:2961`) is 1998.6 calls and 15751 KB a frame for 0.990 ms, and the staged hash-and-copy
(`buffer.c:2959`) is 1678.4 calls and 3810 KB for 0.292 ms. Together about 21.6 MB hashed in 1.36 ms a frame, at
about 16 GB/s, which is the dispatcher's AVX2 loop on this CPU. `perf-own` says the own case is 1973 `own_same`
calls (15745 KB, a 1.205 ms hash step) and that most of them stay own, so the hash is finding them unchanged. A
cheaper change detector would still have to read the bytes, and skipping the hash would restage unchanged buffers,
so this is not a cheap cut. The hash is the largest single function in the clean profile (5.2 to 5.5% of the ticks),
and the draw path is the largest group (about 15%, spread over `render_draw`, `desc_set_cached`, `bind_word`,
`method_acts`, `r3d_pending_flush`, `stage_set` and the replay's send path).

## The stack, ruled out

The clean profile's second function was `render_draw` at 3.7%, sampled at its first instruction, and the function's
frame was 64 KB. Two transient `DescWrites` (25560 bytes each) in its temporal and skinned object branches made it
that large, and `stage_set`'s own `DescWrites` made its frame 38 KB, three calls a draw. Moving them to a
thread-local cut `render_draw` to 15 KB and `stage_set` to 13 KB, which removed the 16-page stack probe from every
draw. Three quiet 50 s runs gave 1953, 1957 and 1962 frames against 1959 and 1984 for the rebuilt baseline, and the
steady windows 36.3 to 36.8 against 36.8 to 37.3. The stack is not the lever, and the entry samples are not the stack
probe. The change was reverted.

## The landing hold, by thread

The clean profile from the same window puts the release thread (then "host thread 10888": `release.c` does not label
itself for the profiler) at 17.3% busy. Its time is `stores_in_avx2` 7.01% of the ticks, `out_rebase_later` 4.06%,
then `rix_track` 0.30%, `gmmu_aliases` 0.29%, `vk_buf_frame_land_one` 0.21%, `alias_add` 0.21%, `count_pages` 0.18%
and `write_pages_stamp` 0.13%. The store is about 40% of the thread and the changed-run scan under the lock about
23%. The page index and the result's table work are under 1% together. The profiler's kernel share is high on every
thread (the sampler), so it is not read as lock cost.

`perf-captures` splits the 5.351 ms hold: invalidate 0.036, the prepare and the changed-run scan (`runs`) 1.045, the
store (`write`) 3.038, pages 0.164, the rebase walk 0.210 and the rest 0.252. The store already runs without the lock
under the gate. So the locked part is about 2.3 ms, and its largest piece is the prepare and the changed-run scan,
one full read of the result's bytes plus the word scan that finds its runs.

Tried and rejected this session: dropping `vk_lock` for the store only while another thread waits for it. `vk_lock`'s
slow path now counted its blocked takes and `vk_can_drop_landing` required one, so an uncontended hold kept the store
under the lock and only a contending GPU thread made it drop. Three 50 s runs gave 1962, 1975 and 1976 frames, steady
36.3 to 37.2 FPS, against 1959 and 1984 with 36.8 to 37.3 for the same source. No change. An uncontended SRWLock
take and release are user-mode, so the gate's drop for each of about 1000 results is not the cost; the work above
the lock is. Reverted, and the rebuilt source (`CB7E2029`) gave 1969 frames and 36.3 to 36.8 in one 50 s run, as
before.

## The scan and the store outside the lock, tried

The default build sets `SNX_ARCEUS_PERF_COMPARE` to 2. That path calls `vk_write_changed_found` with `may_drop` 0, so
its store is under `vk_lock`, and the gate's drop from `6c9117af` runs only on the `SNX_ARCEUS_PERF_COMPARE=0` path.
So the "store already runs without the lock under the gate" reading above was that path, not the default one. A quiet
50 s village with `SNX_ARCEUS_PERF_COMPARE=0` gives 1908 and 1908 frames, 33.9 to 34.8 FPS, against 1977, 1986, 1981
and 36.8 to 37.3 for the default, so the default path stays.

Tried: the release thread finds a result's changed runs and stores them with the lock free. It unlinks the result,
lets `vk_lock` go, runs `out_changed_runs` into thread-local runs, takes the lock again, and carries the runs into the
rebase walk. A gen sends the walk back to a scan when a landing nested in the write's prepare filled the thread's runs
again. A first build moved the scan only. A second also moved the default path's store, with the rebase before the
store as the compare-off path already does, so the result's store is under the gate. Both were measured and reverted.

Instrumented 60 s village (`SNX_ARCEUS_PERF_TIMES=1`, `SNX_ARCEUS_GPU_PROFILE=1`, `SNX_ARCEUS_PROFILE=1`). The
release hold is wall time, so it grows as the lock is given up:

| build | frames | period | release_hold | vk_lock wait | elsewhere | release results |
| --- | --- | --- | --- | --- | --- | --- |
| baseline | 1990 | 34.461 | 6.539 | 6.313 | 1.6 | 1019.4 |
| scan free | 1943 | 35.838 | 10.197 | 5.422 | 224.1 | 796.9 |
| scan and store free | 1952 | 35.868 | 13.551 | 2.335 | 664.9 | 356.1 |

The lock wait falls by about 4 ms and the same landings appear "elsewhere": the GPU thread performs them itself in the
windows the release thread leaves. The frame does not move. Quiet 50 s runs without instrumentation: baseline 1977,
1986, 1981 at 36.8 to 37.3 FPS; scan and store free 1958, 1985, 1969 at 36.2 to 37.1. Neutral, and slightly worse.

Reading: the GPU thread's lock wait is inside its 27 ms recording, and the landing work that held the lock is work it
then does itself. Recording and landing share the CPU, so the frame is limited by their total work, not by the lock.
The landing is on the GPU thread's critical path through the release dependency, and moving it to the other thread or
out of the lock only changes which thread pays. The scan and the store are not the lever, and neither is the lock.

## The pending-result tail

The release gate asks `vk_buf_pending_unsubmitted` whether a storage result is still in the commands recorded since the
last submission (`release.c`, the `r->gate` choice). The function walked `g_out` from the oldest pending result and
returned on the one whose `frame` was the current submission. Results join `g_out` through `vk_buf_writable_commit` in
the order the draw or dispatch made them, and their `frame` is the submission at creation, so the frames along the list
do not decrease and a current-submission result, when one exists, is the tail. Every payload release, 1329 a frame in
the probe, walked the whole list. The clean GPU-thread profile put the function at 1.46% of the ticks, about 0.5 ms a
frame.

It now reads `g_out_tail->frame` and falls back to the walk only when the tail is newer than the current submission,
which the order makes impossible. Three 50 s village runs at the same script gave 1996, 1996 and 1988 frames with steady
windows 36.7 to 37.6 FPS, against 1962, 1973 and 1988 with 36.2 to 37.2 for the same source. The change is recorded in
`docs/build/runtime-changes.md` (`arceus-pending-unsubmitted-tail`).

## The replay's bind groups and the composition walk

The replay rebuilds a whole bind group before a draw. A PERF-29 per-group extension in a 60 s village with the probes
put the methods a frame and those that write the value the register already holds:

| group | methods a frame | same |
| --- | --- | --- |
| uniform | 52913 | 20108 |
| vertex stream | 30155 | 29505 |
| vertex attrib | 25866 | 25257 |
| texture | 18381 | 6194 |
| vertex buffer | 16579 | 9076 |
| polygon | 752 | 643 |
| blend | 620 | 598 |
| color, depth stencil, storage | under 200 each | |

So 84k of the 134k bind registers write the held value. Skipping them is not a lever: on one exe the replay's wall
time with the skip on and off was 10.224 and 10.241 ms a frame, and the sends of a timed draw stayed at 5.9 us. The
engine already stores nothing for a plain register that holds the value (`maxwell3d_method`'s fast path), so those
dispatches are free, and the replay's time is the draw it flushes per draw and the state that does change. The bind
path is closed.

The writable composition did one real O(n) walk. `out_any_meets` (`buffer.c`) asked whether `gfx_overlay` would copy
anything, and walked every result in `g_out` each time. `perf-inplace` counts 470 calls a frame and none entered the
overlay, so every call tested all ~1000 results and found no shared byte. PERF-28 already builds an index
(`src_index`, `g_scand`) of the results on the range's pages, and its comment states that every result `out_meets` or
`out_meets_range` can take is in it. The walk now goes over that list. `pending == 2` already proved the pages are
shared, so the index holds the few results on them, not all of `g_out`. Two 60 s probe runs put `compose_w_empty` at
0.987 to 1.270 ms a frame against 1.301 to 1.509. Quiet 50 s runs gave 1985, 1996 and 1996 frames (36.9 to 37.7 FPS)
against 1996, 1996 and 1988 (36.7 to 37.6), inside the run noise: 0.3 ms of the GPU thread's work does not move the
frame.

## Next

The recording is paced by the draws themselves. The pending-list scan and the composition walk are gone, and a draw's
same-value registers cost nothing. The next costs are `render_draw` (6.12%) and the buffer change hash (XXH3, 5.18%),
then the descriptor-set contents hash (`desc_set_cached`, 1.44%) and the command-list copy (`nvn_oplist_append`,
1.17%). The hash was measured at about memory speed and the landing path is at its ceiling, so look inside
`render_draw`'s per-draw setup, in particular the shader/pipeline reuse rate (`draw_kept`) and the per-draw descriptor
hash.



## The buffer hash, a page at a time

A clean profile of the default build's GPU thread put `render_draw` at 4.53% of the ticks and XXH3 at 4.73%, the two
largest functions. A temporary probe inside `render_draw` split its wall time a frame: the vertex buffers (`buf_get`
and its staging) were the largest part at 5.4 ms, then the transform feedback bindings (3.2), the descriptor sets (3.0)
and the keys and shaders (1.9). The GPU pass table of the same build put the passes at 6.5 ms a frame against 25.5 ms
from the frame's first pass to its last, so the frame is limited by the recording's CPU work and not by the GPU.

`perf-own` named the hashing: 1749 own-buffer checks a frame (1014 after a GPU-side write, 735 after a CPU write)
read 14.5 MB, and the staged path 3.9 MB, for 20.3 MB and 1.30 ms of XXH3 a frame. The probe `perf-same` answered
that a byte-accurate record would clear every one of the 1014 GPU-side checks: no stamped byte lay in the range,
only somewhere on its pages. The write tracking is per 4 KB page, so a landed result or an xfb output that shares a
page with a static mesh sends every range on that page back through the whole hash. A first attempt recorded the
bytes of each page's newest write in `write_pages` and answered `gpu_mem_dirty_since` by them; it alone measured
neutral (14.1 MB against 14.5 MB) because the lookups then took the CPU-written branch, whose page record has no
bytes, and it was reverted.

The fix hashes the range a page at a time and folds the page hashes, and keeps each page's hash with the entry
(`Vb.ph`, `Vb.phn`). A page that neither record wrote since the last check keeps its hash and is not read. The
staged path folds the same value as the own path, so an entry moving between them compares like with like. Two 50 s
probe runs put the hashed bytes at 8.2 MB a frame and the two XXH3 sites at 0.63 ms, against 20.3 MB and 1.30 ms.
Quiet 50 s runs at the same script gave 2032 and 2044 frames (steady 38.4 to 39.2 FPS) against 1976 and 2027 (37.0 to
38.1) for the same source. The host test `vulkan_sample` now also checks that one written page of a four-page own
range reads one page's bytes and keeps the other three hashes.

## Next

The recording still spends most of its CPU in the draw path: the vertex lookups and the replay's per-draw sends, the
transform feedback writable copies (883 a frame, 2.8 MB, all whole) and the descriptor sets (2420 new a frame). The
xfb copies read the original bytes even when the draw writes all of them, and their results land 2.9 MB back; the
landing's masked store is 2.2 ms on the release thread. Next: skip the original-bytes read for a capture proven whole,
or cut a part of the per-draw descriptor work. Do not retry the write-record spans, the lock, the landing's scan or
store, the one-draw passes or the replay's same-value skips: all were measured.

## The result block, its header alone

The writable result block that a draw binds was made with `calloc`, so the allocator zeroed all of it: the `GfxOut`
header, the two page lists and the `len` bytes where the caller then reads the original guest bytes. The payload is
written before it is read: `out_map` fills every page list entry, the atlas page sets its own, and the original bytes
come from `read_untracked`, `guest_bytes` or the owned path's baseline at the landing. `gfx_out_new`
(`engine/src/nx/gpu/vk/buffer.c`) now allocates the block and zeroes only the header. With `SNX_ARCEUS_PERF_TIMES=1`
and `SNX_ARCEUS_PERF_PROBES=1` the `perf-writable` record step fell from 0.385 + 0.363 ms a frame (plain +
composed_empty) to about 0.27 + 0.23, with the same calls and bytes. Quiet 50 s village runs at the same script gave 2045
and 2037 frames (steady 38.8-39.1 FPS), inside the 2032-2044 (38.4-39.2) band of the page-hash source and with the cut
below the half-millisecond that the frames can resolve.

## The draw path's vertex lookups, split

A temporary probe (not committed) timed the vertex block of `render_draw` on this exe, 600-present windows at 38 FPS.
In 1894 draws with about 1200 vertex bindings, `draw_last_vertex` was 0.65 to 0.86 ms a frame, the two prefetch passes
0.20 to 0.22, and the buffer lookup loop 3.73 to 3.90. The rest of the earlier section split stands: keys about 1.9,
sets 3.1, xfb 3.1, rec 1.2. So the lookups, not the last-vertex scan or the prefetch, are the vertex block's cost.

Two mechanisms were tried and measured against that split, and reverted:

- Advance an entry's GPU write generation when a lookup finds its range clean, so every later lookup early-outs
  instead of rescanning the range's pages. Neutral: the lookup loop went 3.73 to 3.88 ms, because most vertex lookups
  are staged ranges on the slow path, not clean own buffers on the fast path.
- Hash the staging copy after the copy, so the guest source is read once and the hash reads cache-hot bytes. Bad: the
  staging ring is uncached write-combined memory, and hashing it took 13 to 14 ms in the lookup loop and dropped the
  run to 1884 presents against about 2400. The guest source is cached memory, so two reads of it (the hash and the
  copy) cost far less than one read of the staging ring. The current order is kept.

The slow path is at its own ceiling. The staged path (about 1700 ranges, 3.8 MB) hashes the cached guest source and
copies it to the write-combined staging ring (about 0.95 ms); the copy must happen, and the hash cannot read the
staging ring instead. The own-buffer path hashes about 16 MB of pages the write record marked (about 1.0 ms, at memory
speed), and its 1160 GPU-side checks all answer "no stamped byte in the range", the same answer the byte-record attempt
already measured neutral (the CPU-page branch then hashes). `draw_last_vertex` and the prefetch are not the cost.

## The descriptor cache's second hash, tried

`desc_set_cached` (`engine/src/nx/gpu/vk/render.c`) keys the per-draw set cache on a 64-bit hash and also computed a
second, independent 64-bit hash of every write. The first is stored whole and compared in full, and its top 14 bits
pick the slot, so the second only guards against a first-hash collision. It looked like a small, safe cut: remove the
second hash and its per-field mixes, keep the same first hash, seed, slot and comparison.

A temporary `stage_set` probe (not committed, 600-frame windows, the same village script) timed the two sets apart on
one exe pair. With both hashes (old) `vset`/`fset` were 1.19/1.51 and 1.30/1.68 ms a frame (2.70 and 2.98 together);
with the first hash alone 1.15/1.44 and 1.33/1.70 (2.59 and 3.02 together). The change is inside the noise, about
0.05 to 0.1 ms a frame, below the half-millisecond the frames resolve. The reason is that `stage_set`'s 3 ms a frame
is mostly building the `DescWrites`, resolving the textures and `vk_rec_new_set`; the hash is roughly 0.15 ms over
about 2970 calls a frame, so halving it saves about 0.06 ms. It is not a lever, so the second hash stays.

## A proven-whole capture's landing

A transform feedback capture whose draw writes every byte of its binding was still reading guest memory into the
result's snapshot `org`, then copying that snapshot into the staging buffer, and its landing compared every byte of
the result with the snapshot to find what to store. `perf-captures` shows the scale: 996 captures and 3.25 MB a
frame, and `perf-writable` puts the plain path's original step at 0.21 ms, its staging copy at 0.05 and the landing's
store step at 2.79 ms with its changed-run step at 0.97.

The draw already proves the whole write. `xfb_whole` uses the rule PERF-20 already counted: no geometry or
tessellation stage, a buffer not resumed from its counter, a guest topology drawn as itself with no restart, and at
least the binding's size captured (`v * stride >= size`). The capture now goes through
`vk_buf_copy_writable_whole`, which sets `GfxOut.whole`, reads guest memory once into the staging instead of into
`org` and then into the staging, and leaves `org` unset. The landing needs no original bytes for such a result.
`whole_clean_pages` asks the CPU write tracking (`written_since_gva`) and the front-end write record
(`gpu_mem_dirty_since`) for each 4 KB page after the prepare's flushes, and `vk_write_changed_whole` stores each page
the guest still holds whole, under the same landing gate and the same lock drop, and leaves the pages the CPU or the
front end wrote. It never overwrites a byte the guest wrote, so it is conservative where the byte rule was exact, but
the probe counts only about 130 KB a frame those pages cover. A later composed result is rebased from the whole
result's whole span, which is equivalent to its changed runs because an unchanged byte equals the original.

On one exe pair in the village, `SNX_ARCEUS_PERF_TIMES=1` and `SNX_ARCEUS_PERF_PROBES=1`, the landing's store step
fell from 2.785 to 1.607 ms a frame and its changed-run step from 0.974 to 0.346, and `perf-land`'s landing loop fell
from 4.660 to 2.808 ms. The plain path's original and staging steps together fell from about 0.26 to 0.22 ms. Quiet
60 s runs at the same script gave 40.9-41.5 and 39.7-40.3 FPS (frames 2546 and 2488) against 38.6-39.1, 38.2-38.6
and 38.1-38.9 (2423, 2418 and 2423) for a build of the same source without it. The largest gain is the release
thread's landing, which the guest waits for at its sync point.

## The whole landing's store, and a composed whole capture

The default landing mode is `SNX_ARCEUS_PERF_COMPARE=2`. Its branch filled a whole result's changed runs from the
result's whole span and then skipped every store: only the non-whole branch called `vk_write_changed_found`. So with
the experiment set the game runs with, a proven-whole capture never reached guest memory, and the previous section's
store step (2.785 to 1.607 ms) and frame rate compared that skip against the old compare landing. The store is back:
`vk_buf_frame_land_one` sends a whole result through `vk_write_changed_whole` in both modes. On one exe pair built in
this session the restored store put `wc_bytes` at 1732.6 KB a frame against 748.4 KB with the skip, and the release
thread's write step at 4.088 ms against 1.272. The whole store writes the clean pages whole (about 2.8 MB a frame)
instead of the changed bytes (about 1.7 MB), so it is not cheaper than the old compare, and the quiet runs below show
that.

A composed whole capture now skips its original read and its composition too. Its draw writes every byte of its
binding after the pending draws, so the pending results' bytes are its to replace. `buf_copy_writable` keeps
`whole` set when `gfx_gpu_src` returns 2, reads no `org`, leaves `composed` clear and skips `gfx_overlay`. The landing
needs a page test that tells an older result's landing from a foreign front-end write. `gpu_mem_written_result`
(`engine/src/nx/gpu/maxwell/maxwell3d.c`) records a whole result's store in the usual generation table but not in a
new foreign table, and `gpu_mem_dirty_since_foreign` reads only that table. Landings run in result order, so a landing
stamp on the page at this one's landing is an older result this draw wrote over. A render target merge, a release, a
clear or a publication still stamps the foreign table and keeps its page. A new `check_whole_land` in
`engine/tests/vulkan_compare.py` fails on the regression: a whole result in compare mode must land.

With `SNX_ARCEUS_PERF_TIMES=1` and `SNX_ARCEUS_PERF_PROBES=1`, 1500-present runs at the village script, the composed
captures' `perf-writable` steps fell from original/copy/overlay 0.197/0.080/0.218 ms a frame to 0.011/0.013/0.012.
Quiet 60 s runs at the same script: the committed source 41.0-41.1 and 40.5-40.9 FPS (frames 2534 and 2499), the
source with the store fix alone 39.3-39.5 and 37.2-38.6 (2461 and 2392), and this unit 41.9 and 41.3-41.6 (2564 and
2544). The store fix alone is slower than the skip. The composed cut recovers more than the store costs and beats
the committed source.

## The whole store's lock

The whole landing dropped `vk_lock` for its store, as the masked block pass does (`vk_can_drop_landing`). For the
masked pass the drop pays: the store computes a changed byte at a time and the GPU thread can record while it runs.
A proved-whole result's store is one copy of its pages, though, and it is short. Temporary timers inside
`vk_write_changed_whole` (not committed, `SNX_ARCEUS_PERF_TIMES=1`, 1500-present village probe) split its 4.58 ms a
frame: gate 0.028, prepare 0.095, the clean-page test 0.083, `vk_unlock` 0.140, the copy 0.864 for 2.9 MB, and the
re-take of `vk_lock` **3.995 ms**. Over about 913 results a frame the release thread waited for the GPU thread to
give the lock back after each one, about 4.4 us a time, and the GPU thread had taken it in the window the drop
opened. The copy is not the cost, the re-take is.

The whole store now keeps `vk_lock`. On the probe the release thread's contended takes fell from 150.7 calls and
5.223 ms a frame to 17.0 and 1.524, the GPU thread's own rose from 169.6 and 5.329 to 58.0 and 6.576, and the release
thread's hold from 7.864 to 4.610 ms, so a net 2.4 ms of lock wait a frame went. The frame rate follows weakly,
because the release thread's wait overlapped the GPU thread's recording: one exe pair built in this session that
differs only in this line gave 2536, 2526 and 2565 presents against 2567, 2561 and 2568, and steady windows of 41.38,
40.96 and 41.78 against 42.16, 42.00 and 41.82 FPS. The whole store's own cost is now about 1.1 ms a frame, close to
the copy's floor.

## Next

A whole landing is now a cheap copy under a lock it keeps, so the landing is not the lever. The recording is still
the frame's limit (`start_end` about 28 ms for about 1657 draws): the draw path's per-draw setup, the vertex lookups
(about 3.9 ms) and the transform feedback staging copy (2.9 MB a frame into the write-combined ring) remain. Next:
try the whole capture's staging copy, which the XFB binding never reads because the draw only captures into it, or a
part of `render_draw`'s per-draw work. Do not retry: the write-record spans, the landing's scan or store, the
one-draw passes, the replay's same-value skips, hashing the staging copy, advancing the write generation on a clean
fast-path check, cutting the descriptor cache's second hash, or the plain capture's original read. All were measured.

## The whole capture's staging copy

A proven-whole transform feedback capture writes every byte of its binding on the GPU, yet `buf_copy_writable` still
copied the guest's bytes into the write-combined staging for each capture with no pending result (`whole && pending
!= 2`). In the village that was the plain path's 1.5 MB and 0.214 ms a frame. The staging is the capture's target and
the draw never reads it: the capture is the draw's last binding, a storage read of the same range is recorded before
it and the capture reuses that binding's buffer, and the vertex, index and constant reads are copied into their own
staging before the capture. `render_draw` now checks the capture's range against the draw's vertex streams, index
buffer, storage bindings and constant bindings, and asks for the copy only when one meets it, logging one line if that
ever happens. In the village none met it.

Measurement, one exe pair built in this session that differs only here, `SNX_ARCEUS_PERF_TIMES=1` and
`SNX_ARCEUS_PERF_PROBES=1`, 90 s at the village script: the plain path's copy step fell from 0.214 to 0.015 ms a frame
and `start_end` from 28.78 to 28.19 ms, while the 996 whole captures, 3.25 MB and the composed path were unchanged.
Quiet 60 s runs gave 2556, 2554 and 2562 frames with steady windows 41.7-41.8 FPS against 2567, 2524 and 2582 with
41.1-42.2. The cut is under 0.5 ms, so the frame rate is within the run noise and the probe step is the decisive
number.

The recording is still the frame's limit (`start_end` about 28 ms for about 1657 draws). Next: cut a part of
`render_draw`'s per-draw setup (the vertex lookups, the descriptor sets, the replay's per-draw sends). Do not retry the
whole capture's staging pre-copy now, and the earlier list stands.

## The replay's repeated binds

A frame job's `NvnNativeReplayHost` is made empty for each frame while the engine channel keeps the bind registers of
the frame before. The replay marked every bind packet dirty, so it rebuilt and decoded the whole group at the next draw
even when the game re-bound the value the registers already held. The game does that: before this unit `perf-p29`
counted 48.4 of 76.9 bind registers a draw as writing the held value, and by group the vertex stream was 29,505 of
30,155 and the vertex attrib 25,257 of 25,866. The earlier same-value skip tested the dispatch after the decode and was
neutral because `maxwell3d_method` already stores nothing for a held value. The build and the decode were the cost.

`replay_host_begin` seeds the fields the skip compares with values no bind names, because the empty host must still send
an empty bind once against the engine's older registers. `replay_host_bind_vertex_attrib` and
`replay_host_bind_vertex_stream` mark their group dirty only when the array changes, and `replay_host_bind_buffer` does
the same for `NVN_BIND_VERTEX` and `NVN_BIND_UNIFORM` by the entry's range, size and flags. An unchanged bind writes
only registers that already hold these values, so no words are built and none are decoded. Storage and texture binds
still send every time, because their words run MME macros whose effect is not a plain register store.

In the village with `SNX_ARCEUS_PERF_TIMES=1` and `SNX_ARCEUS_PERF_PROBES=1` a timed draw's words fell from 102.3 to
63.0 and its 3D register methods from 85.5 to 49.7, `draws_ms` from 9.3 to 8.8 ms and `start_end` from 28.0 to 27.7 ms
a frame. Quiet 60 s runs at the same script gave 2593, 2633 and 2628 frames (steady 43.0-43.9 FPS) against 2567, 2524
and 2582 (41.1-42.2) for the committed source. The cut is about 0.5 ms a frame. The replay's remaining sends are each
draw's own words and the state that changes.

## Next

The recording is still the frame's limit (`start_end` about 27.7 ms for about 1893 draws). The bind groups are now
delta state, so the next costs are `render_draw`'s per-draw setup, the buffer change hash (XXH3) and the descriptor
sets. Do not retry: the whole capture's staging pre-copy, the write-record spans, the landing's scan or store, the
one-draw passes, the replay's method-level same-value skips, hashing the staging copy, advancing the write generation,
the descriptor cache's second hash, the plain capture's original read, or the same-value skip on texture and storage
binds (their words are MME macros).

## The staged range, hashed and copied in one pass

The page-hash unit (`208bf2ac`) made the own path and the staged path fold one hash per 4 KB page, so an entry's hash
compares like with like when it moves between them. That replaced the staged path's old `vk_hash_copy` (one XXH3 over
the whole range, then `memcpy`) with `hash_pages` followed by a separate `memcpy`. The two became a hash pass and a
copy pass over the same source, where the code comment still describes data "copied as it is hashed and read once".
The obvious cut was to restore the single pass while keeping the page-folded hash, copying each page right after the
XXH3 that read it so the copy reads the page out of cache.

A helper `hash_pages_copy` did that: for each page, `p = vk_hash(src + o, n)` then `memcpy(dst + o, src + o, n)`,
folded exactly as `hash_pages` folds a page with no clean bits. It measured neutral. On one pair of 90 s village
probes with `SNX_ARCEUS_PERF_TIMES=1 SNX_ARCEUS_PERF_PROBES=1` (base `3AF40DB6`, the fused build in this session) the
staged path's hash + copy step was `0.927` against `0.921` ms a frame for `3814.3` against `3813.0` KB, `start_end`
`27.668` against `27.674` ms, `draws_ms` `8.654` against `8.644`. The hash-caller line even read `0.292` against
`0.314` ms for the staged site. The source is cached guest memory and the second read is cache-hot, so the separate
copy pass does not read it out of memory again. The two-pass form stays and the helper is not committed. This is the
same answer the earlier rejected "hash the staging copy after the copy" gave for a different reason: the cost is not
the source read.

## The GPU thread on the current exe, by function

A fresh `--profile=1` window (40 to 50 s, the village script, no `PERF_TIMES`) on the exe built from `3ef81caa`
shows where the recording's CPU goes now that the bind groups are delta state. The GPU thread is busy `75.6%` of
wall (`runtime 59.9%`, `host 15.7%`, `wait 24.4%`). At about `0.24` ms a frame for one percentage point, the top
self-time functions are `render_draw` 5.30, XXH3's long loop 2.77 plus its multiply 0.33, `desc_set_cached` 1.68,
`stage_set` 1.51, `buf_get` 1.38, `method_acts` 1.37, `nvn_oplist_next` 1.26, `vk_buf_prefetch` 1.07 plus 0.25,
`write_pages_since` 1.07, `bind_word` 1.06, `nvn_list_publish` 0.95, `tex_from_tic` 0.95, `pend_hit` 0.91,
`maxwell3d_method` 0.89 and `nvn_word_stream_next` 0.89. The exe with `--nvn_measure=1` in the same village settles
at 41 FPS with `guest_ms` 3.0, `gpu_ms` 20.5 and `frame_ms` median 24.2 (`p99` 28.3), and no frame over 50 ms after
the load. The load itself still stutters: 971 texture uploads of 243 MB and 65 render targets made, 9 frames over
50 ms in that window, the slowest 204 ms.

## The bind word's sink lookup

`bind_word` (`engine/src/nx/gpu/nvn/nvn_params.c`) read the thread-local `nvn_word_sink` for every word of every bind
packet. On Windows a thread-local pointer is four dependent loads (the TLS index, the TEB, its TLS block and the
pointer), and a village frame builds more than 100k bind words. The sink is fixed for a whole packet: `nvn_native.c`
sets `nvn_word_sink` before `replay_bind_send_all` or `nvn_draw_words` and clears it after. The writer of the packet now
takes it once, in `bind_writer` and the `sink` field of `NvnBindWriter`, and `bind_word`, `bind_header` and `bind_value`
read `w->sink`.

A per-pc profile of the GPU thread (a temporary `SNX_PROF_PC` option, the village, 40 to 50 s) put `bind_word`'s own
share at 1.05% of the ticks before and 0.52% after, about 0.13 ms a frame. On one exe pair built in this session with
`SNX_ARCEUS_PERF_TIMES=1` and `SNX_ARCEUS_PERF_PROBES=1`, `draws_ms` was 8.576, 8.563, 9.179 and 8.902 before and 8.731,
8.673, 8.587 and 8.640 after, and `start_end` was 27.276, 27.281, 29.296 and 28.388 against 27.837, 27.220, 26.978 and
27.147, within the run noise. A quiet 60 s village run gave 2490 frames and steady windows of 39.1 to 41.8 FPS. The
frame is near GPU bound, so the cut shows in the replay's own time and not in frames.

The same per-pc profile closes the old lead. `render_draw`'s own self time is diffuse: its largest inlined parts are the
index scan (`draw_last_vertex`, already vectorized by SSE2), `fs_key`, `draw_key` and the viewport and scissor setup, and
none of them dominates. The descriptor cache's hash is small, as the second-hash test already showed. Inlining
`nvn_oplist_next` was built and measured neutral: `draws_ms` 8.576, 8.563, 9.179 and 8.902 against 8.614, 8.832, 9.032
and 9.286 for the inlined build, and it was reverted.

## Next

The replay's draw send is the largest single block left (`draws_ms` about 8.6 ms a frame, about 90% of it the send and
not the decode). Cut one redundant step of the send, or take the load's texture upload stutter next. Do not retry: the
staged hash and copy fused (neutral), the whole capture's staging pre-copy, the write-record spans, the landing's scan or
store, the one-draw passes, the replay's method-level same-value skips, hashing the staging copy, advancing the write
generation, the descriptor cache's second hash, the plain capture's original read, the same-value skip on texture and
storage binds, inlining `nvn_oplist_next` (neutral), or a hand vectorization of `draw_last_vertex` (the compiler already
does it).

## The shipped send and the probe's send

The replay's builders have sent their methods straight to the 3D engine since the FPS play set:
`SNX_ARCEUS_PERF_REPLAY` defaults to 3 (`perf_level` in `perf_times.h`, `main.c`), so `bind_word` writes no word stream
when a sink is set and `bind_header`/`bind_value` take the direct forms. The PERF-29 probe turns the sink off for the
one draw in 16 that it times (`replay_host_draw_sent` takes the sink only when `!g_replay_timed`), so its
`ms=all/send/decode` split (0.0068, 0.0053, 0.0005 s a timed draw) times the fallback encode-then-decode, not the
shipped send. `draws_ms` is the shipped path (`PRP_PLAIN_NS`, the untimed draws). The correction matters: "about 90% of
it the send and not the decode" describes a path the game does not take, so the earlier Next above is not the lever.

A fresh rebuild of the committed source (`fdcd7416`, exe `ED16ECB3`), 60 to 70 s in the village with `--profile=1`,
puts the GPU thread busy 75.0% of the wall and waiting 25.0%. The shipped replay's own shares are small:
`replay_host_draw_sent` 1.02, `bind_word` 0.81, `maxwell3d_method` 0.70, `replay_sink_method` 0.68, `replay_list_at` 0.99
and `method_acts` 1.20 (which also runs the game's own macros). `nvn_word_stream_next` 0.77 is the game's recorded method
streams, not the draw send. The top self is `render_draw` 5.21, XXH3's long loop 2.65, `gmmu_l1_index` 1.87,
`desc_set_cached` 1.67, `mem_mapped_run` 1.59, `nvn_oplist_next` 1.59, `stage_set` 1.40, `write_pages_since` 1.38,
`buf_get` 1.25, `vk_buf_prefetch` 1.18 and `tex_from_tic` 1.09. The frame is GPU bound (`gpu_ms` about 20.5 against a
24.2 ms median), so a cut here lowers the CPU busy time, not the frame rate.

## The capture page walk by run, tried

`range_pages` (`buffer.c`) translated each GPU page of a buffer range with `gmmu_translate`, one table walk a page.
`gmmu_run` follows the PTE's run hint, so mapping a run's pages should take one walk. A helper filled each linear run's
pages (consecutive guest pages) and stepped over an unmapped page. It measured neutral. On one exe pair built in this
session (base `ED16ECB3`, helper `0C6FE65E`), the 60 to 70 s village profile put `mem_mapped_run` at 1.59% before and
2.04% after, `gmmu_l1_index` at 1.87% and 1.85%, and `buf_get` at 1.25% and 1.06%. The village's ranges are short
(`wb_bytes` 3.3 MB over `wb_outputs` 1021, under a page a result), so a run walk has little to join, and the
translation cost is the per-access walk of `gmmu_run` itself, not these loops. Reverted.

## The GPU translation cache, tried

`gmmu_l1_index` (1.87%), `mem_mapped_run` (1.59%) and `gmmu_aliases` (0.93%) were the largest coherent block left, so
the next unit asked whether the page walk repeats. Temporary counters on this build answered that it does and that the
walk is still the floor. In the steady village (`--profile=1`, 50 to 60 s) `gmmu_translate` ran 14.7M times per 5 s and
`gmmu_run` 9.5M, and `mem_mapped_run` 10.1M of which 99.0% took its thread-local run cache. `gmmu_map` ran 0 times per
5 s and `g_unmap_gen` never moved, so the page table and the guest memory behind it held still.

A per-thread translation cache then answered 95.7% of the `gmmu_translate` calls (14.2M of 14.8M per 5 s). It was built
to ship: 1024 direct-mapped entries of the GPU page, its guest page and a generation packed from the page table's and
`mem_unmap_generation`'s counters, the page table's moved twice around `gmmu_map` and `gmmu_unmap`. It measured worse,
not better. On one exe pair built this session (base `B1955235`, cache `B6C4729B`), the same 60 s village script with
`--nvn_measure=1`:

- base: 2543 frames, steady 41.3 to 41.9 FPS, `guest_ms` 3.132, `gpu_ms` 20.310, `frame_ms` median 23.820, p99 26.884,
  GPU thread cpu 70.2% busy 75.2%.
- cache: 2458 frames, steady 39.1 to 41.1 FPS, `guest_ms` 3.155, `gpu_ms` 21.342, `frame_ms` median 24.658, p99 31.097,
  GPU thread cpu 74.4% busy 74.9%.

The cache burns about 4 points of process CPU and loses about 3% of the frames. The two page-table loads are L1-cache
resident and the index is two shifts, while the cache check adds a 24 KB thread-local probe and two generation loads.
The walk is the floor, and `gmmu_run`'s single walk per range is already the cheaper form of it. Reverted, and address
translation is not a lever.

## The load's stall is the game's own unpack

The remaining stutter is in the first 25 s, and it is not the runtime's. Fresh profiles of the load (a 42 s run) put a
1264 ms frame at 12.15 s and many 50 to 200 ms frames from 12 to 21 s. Every one of them logs 0 shaders translated, 0
pipelines made, 0 render targets made, 0 texture uploads and 0 ms in finishes. In the 10 to 20 s window the GPU thread
is only 38% busy (wait 62%) and no thread is saturated: `guest 80 main` is 30% busy (game 20.1%) and waits 70%, and
the next three guest threads are about 24 to 28% busy. At 11.49 s the game opens `ha_area00.gfpak` (68,017.6 KB),
the 1264 ms frame follows, and the four guest threads then run the game's own parallel unpack (`game` 15 to 20% each).
The file is mapped by `romfs_map` and its read is a memcpy, so the wall time is the guest's decompression, not the
read or an upload. The steady village after 25 s has no frame over 50 ms.

## The frame's owner, corrected

The earlier "Next" read the frame as GPU bound from `nvn_measure`'s `gpu_ms` (about 20.3 ms against a 23.8 ms median).
That number is not the GPU's work. The run skill says `gpu_ms` also counts the CPU gaps between the submissions, and the
GPU pass table from the same run says the same. A 70 s village run on the shipped exe (`--profile=1 --vk_gpu_profile=1
--nvn_measure=1 --fullscreen=1`, 2903 presents, steady windows 40.0 to 41.3 FPS) put the passes at 6.43 ms a frame and
the span from the frame's first pass to its last at 23.36 ms. The 16.9 ms between them are gaps: 9.20 ms with copies
(81.4 a frame, 3.23 MB of buffer copies and 23.8 image copies), 7.43 ms with barriers only (401 barriers a frame) and
0.30 ms with dispatches. Most of the gap is across a submission (copies 6.55 ms over 8.1, barriers 6.75 ms over 10.2),
so the GPU is idle waiting for the CPU's next submission.

The GPU thread is the pacer and it is the recorder, not the GPU. Over the window 60 to 70 s it is cpu 72.8% (kernel
18.3%), busy 75.8% (runtime 59.4%, host 16.4%) and wait 24.2%. At a 23.8 ms frame that is about 18 ms of recording plus
a 5.8 ms wait at the frame recycle for the GPU to finish the tail. The GPU's own passes are 6.43 ms, so the frame is the
recorder's ~18 ms and not GPU compute. This agrees with the earlier reading in "The buffer hash, a page at a time" ("the
passes at 6.5 ms a frame against 25.5 ms from the frame's first pass to its last, so the frame is limited by the
recording's CPU work") and with the two experiments that already showed CPU sensitivity. The GPU translation cache,
which added CPU, lost 3% of the frames. The whole store's lock cut a wait and not recording work, and the frames held.

The symbolic profile of the GPU thread (`llvm-addr2line` on `0x140000000 + offset`) tops out at `render_draw` 5.26%,
`XXH3_hashLong_internal_loop` 3.66%, `mem_mapped_run` 2.77%, `desc_set_cached` 1.84%, `nvn_oplist_next` 1.78%,
`method_acts` 1.58%, `buf_get` 1.44%, `write_pages_since` 1.33%, `stage_set` 1.21%, `nvn_word_stream_next` 1.17%,
`tex_from_tic` 1.15%, `bind_word` 1.07%, `replay_host_draw_sent` 1.03%, `gmmu_l1_index` 1.03% and 0.95%, `vk_buf_prefetch`
0.93%, `gmmu_aliases` 0.89%. No single one is large and most already carry a do-not-retry entry, so a CPU cut still
lowers the frame in proportion but no remaining block is a large lever on its own. The separate Vulkan recorder thread
is only 25.1% busy (nvoglv64 19.1% is the driver inside the recording calls), so it does not gate the frame.

## Next

The frame is CPU-recording paced. The GPU passes are 6.43 ms and the recorder's ~18 ms sets the 40 FPS, so the CPU path
stays the lever and the "large GPU change" the earlier Next asked about is not it. A GPU cut would shorten only the
~5.8 ms GPU tail, less than the ~18 ms of recording. The named blocks left are each small (`render_draw` 5.26, XXH3
3.66, `mem_mapped_run` 2.77, `desc_set_cached` 1.84, `nvn_oplist_next` 1.78, `method_acts` 1.58) and they are the same
diffuse CPU work the earlier units could not turn into frames, so reaching 60 FPS from here is a large and incremental
effort. Do not retry the GPU page translation cache (worse), the capture page walk by run (neutral), inlining
`nvn_oplist_next`, or the earlier do-not-retry list. The load hitch (the 1264 ms frame at 12.15 s) remains the game's own
unpack and has no runtime fix.

## The descriptor set, written every draw

The CPU path is the lever, so the large effort starts with what the recording rebuilds each draw. A fresh 80 s village run
on the shipped exe (`B1955235`, clean source, rebuilt clean as `DD9EB3E4` in this session) with `--profile=1
--vk_gpu_profile=1 --nvn_measure=1 --fullscreen=1` and the village script gave 3228 presents and steady `frame_ms` medians
of 24.18 to 24.30 ms. The periodic `vulkan:` line (every 600 presents) counts per frame: 1892 draws, 2419 descriptor sets
written new, 1366 reused and 1033 draws that kept the last one's shaders and pipeline (55%).

The symbolized GPU thread (`llvm-addr2line` on `0x140000000 + offset`, window 70 to 80 s) tops out at `render_draw` 5.91,
the host `ntdll` `memcpy` 3.73, XXH3 2.68, `desc_set_cached` 1.65, `mem_mapped_run` 1.59, `stage_set` 1.57, `buf_get`
1.37, `method_acts` 1.25, `nvn_oplist_next` 1.25, `replay_host_draw_sent` 1.09, `write_pages_since` 1.09, `replay_list_at`
1.05, `tex_from_tic` 0.97, `replay_sink_method` 0.93, `gmmu_aliases` 0.93, `vk_buf_prefetch` 0.93 and `pend_hit` 0.91.
The thread's host time is 16.9%, of which `ntdll` is 11.1% (3.73% of it the `memcpy`, the rest sync and heap) and
`ucrtbase` 4.8% (`malloc`/`free`). The descriptor writes go through `rec_push` into the ring, so new sets cost the memcpy
and the allocation on the way to the recording thread.

### Cross-frame descriptor set reuse, tried

A set lives in its frame slot's descriptor pool, which resets when the slot comes round again two frames on, so a set made
in one frame is still alive through the next. The content cache was extended to answer a request from the frame before's
slot too (accept `frame - entry.frame < VK_FRAMES`) so a set whose writes repeat across frames is reused instead of made
again. It measured neutral. On one exe pair built in this session (base `B1955235`, the cross-frame build `69A1133E`), the
same run gave 2414 new and 1376 reused per frame against 2419 and 1366 for the base, so no request was answered across
frames, and the steady `frame_ms` medians were 24.18 to 24.23 against 24.20 to 24.30. The sets do not repeat from frame to
frame. Reverted.

### What the sets differ by

There are 2414 sets written a frame for 1892 draws, and each bakes the per-object inputs into the set: a constant
buffer's buffer and offset (`cb_get`), the storage buffers and the textures. The within-frame reuse (1366, 36%) is the
shared state, the targets, some textures and a draw of one object in more than one pass. No set repeats across a frame, so
at least one write differs every draw. The standing candidate is the per-object constant buffer offset: the NVN model
places each object's constants at a new offset in a pool, so the vertex and fragment sets change every draw even when the
pipeline and the textures do not, and the whole `desc_set_cached` hash (1.65%) and the write marshalling are paid each
draw. A probe that counts sets differing only by a uniform buffer offset would confirm it.

The lever is that offset. A `VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC` binding writes the buffer at offset 0 with the
shader's range, and the per-draw offset goes through `vkCmdBindDescriptorSets`'s `pDynamicOffsets`. The set then depends on
the buffer and the range alone, so every draw of a pass that uses the same constant buffer shares one set, and the ~2414
written sets and their marshalling fall. Two things make it more than a swap of the type. The runtime substitutes offsets
for its own blocks (the temporal camera block, the grade look block, the fog bank mute block), so the true offset must
travel with the binding, and every dynamic binding slot needs an offset in layout order for every draw, written or not. A
wrong offset is a wrong picture and not a crash, so the change needs a check of the picture, not only of the frame count.
The recording thread's update work and the descriptor pools' pressure fall with it.

Next: the dynamic offsets for the constant buffers, or a split of a stage's set into the per-pass descriptors (targets and
textures) and the per-draw ones. Both are multi-session and need the picture check. Do not retry cross-frame descriptor
set reuse (neutral, the sets differ per draw).

## The dynamic offset, and the device's limit

The constant buffer's offset moves from the set into the bind, as `VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC`: the
descriptor holds the buffer at offset 0 with the shader's range, and `vkCmdBindDescriptorSets`'s `pDynamicOffsets`
carries the real offset, which Vulkan adds to the descriptor's offset. The effective range is the same as before
(`[o, o + range)`), so the picture is unchanged by construction. The set cache (`desc_set_cached`) then hashes buffer and
range alone, and the bind compares the offsets too (`g_dyn.offs`) so a reused set still gets this draw's block.

The first implementation made all 18 constant buffers dynamic. The validation layer refused it: this GPU (RTX 2060
SUPER, driver 9b4a0000) reports `maxDescriptorSetUniformBuffersDynamic` 15, and a pipeline layout counts the dynamic
uniform buffers over all its sets. The layout has 5 stage sets, so 18 a set is 90 against a limit of 15
(`VUID-VkPipelineLayoutCreateInfo-descriptorType-03030`). The driver still ran, but the image is not guaranteed on
another GPU, so the change cannot cover all 18.

A per-buffer test found which one matters. Making cbuf 0 to 2 dynamic in every stage set (3 a set, 15 over five sets) was
neutral: 2417 new and 1366 reused sets a frame, the baseline. Making only cbuf 6 dynamic recovered nearly all of the
all-18 saving: 1634 new and 2154 reused a frame. So the per-draw offset is cbuf 6, the draw's object block, and that is
what the 811 offset-only sets a frame carried. The mask `VK_CB_DYN_MASK` (`gpu/vk/vk.h`) is bit 6, which is 5 dynamic
uniform buffers over the five sets, inside the limit. The validation layer is clean with `--vk_validation=1`: no
03030, 03038, dynamic offset range or unwritten descriptor rule fires.

The result on the village (80 s runs, `--profile=1 --vk_gpu_profile=1 --nvn_measure=1 --fullscreen=1`) is two runs
whose steady `frame_ms` medians are 23.69 to 23.77 and 23.42 to 23.59 ms against the baseline 24.18 to 24.30. The sets
written a frame are 1634 and 1614 against 2419, and the reused 2154 and 2175 against 1366. In the GPU thread's
symbolized profile `desc_set_cached` leaves the top list (1.65% before), the host `memcpy` falls 3.73 to 3.51 and XXH3
2.68 to 2.49. That is about 2 to 3% of the frame, so the descriptor set was a small lever, not the owner of the busy
time.

The residual 1634 sets still differ every draw by something other than cbuf 6: the storage buffers and the textures,
which fill the set's key with their own offsets and views. Those are the next candidate, but storage buffers have the
same device shape (`maxDescriptorSetStorageBuffersDynamic` 16 over the whole layout), so the split of a stage's set into
a per-pass set and a per-draw set is the more direct lever.

## The residual sets are the constant buffers' own objects

The next question was which descriptors the residual ~1614 sets differ by, so the probe hashed the constant buffers, the
storage buffers, the images and the textures separately. A temporary per-family probe on the shipped exe, in a 60 s
village run (`--fullscreen=1 --nvn_measure=1 --vk_gpu_profile=1`, the village script), wrote each family's contents into
a 2^17 open-addressed per-frame set and counted the first sighting a frame, per stage. The set cache itself is the
sanity check: the layout-only variant counts once a frame, and the full variant matches `g_vk_dset_new`.

The answer is the constant buffers, and only them. For the vertex stage at 2400 presents the full variant has 2,018,756
new sets; the "only the constant buffers" variant has the same 2,018,756, and the hash without the constant buffers
falls to 22,343. The "no storage buffers", "no textures", "no images" and "no indexed tables" variants all stay at the
full count, so the storage buffers, the textures and the images are stable across the draws that repeat. The fragment
stage is the same up to its larger texture share (784,497 full against 711,499 over the constant buffers alone).

The constant buffers differ by their **buffer object**, not by their offset. Zeroing every constant buffer's offset in
the key, which is the all-dynamic counterfactual, leaves 1,294,984 of the vertex stage's 1,329,135 new sets (2.6% fewer):
the offsets are not what the sets differ by. Keeping only each constant buffer's `VkBuffer` and dropping its offset and
range still leaves 1,288,310, or 97% of the full count. Per buffer, the change is spread: at 2400 presents cbuf 6 adds
~410 new vertex sets a frame, cbuf 7 ~250 and cbuf 8 ~225 fragment sets, cbuf 9 ~95 vertex sets, cbuf 1 and cbuf 3 ~20
and ~40. So each object's constant block sits at its own guest range and is served by its own `VkBuffer`
(`buf_get`'s own or staging copy), and different draws name different buffers. A dynamic offset adds to a descriptor's
offset inside one buffer; it cannot merge descriptors that name different buffers. The device's
`maxDescriptorSetUniformBuffersDynamic` 15 over the five stage sets would also cap the dynamic constant buffers at three
anyway, so no further constant buffer can move to the bind.

The variation is not shader variety: the distinct constant-buffer binding subsets a frame are ~13 for the vertex stage
and ~21 for the fragment stage, against ~1130 and ~375 distinct buffer tuples. And each new set is cheap: the vertex set
writes 2.7 descriptors and the fragment set 7.9, every write is one descriptor (no write has a 64-element or larger
array, so the indexed texture table is not in this scene), and the frame writes ~4,375 descriptors in all, about 105 KB.
The descriptor marshalling therefore is not the GPU thread's 3.5% host `memcpy`; that is the buffer copies and the
command ring.

The split of a stage's set into a per-pass set and a per-draw set does not help either. The per-object constant buffers
are the per-draw part, so the per-draw set churns every draw as before, and the per-pass set would only take out the
storage buffers, textures and images, which already repeat. Further dynamic constant buffers, the split, and a
per-family probe of the descriptor set are closed. The next named block on the GPU thread is the host `memcpy` (3.5%),
and it is not the descriptors: split it between the per-draw buffer staging copies (`cb_get`, `vk_buf_get_strict`) and
the command ring (`rec_push`) before choosing a lever.

## The host memcpy is the vertex streams' staging

The GPU thread's host `memcpy` block (`ntdll`) was the next named site after the descriptor set. A temporary probe split
it by caller on the unit 30 exe (`A8A4542D`, clean source; the probe was built, run, and reverted). It counted the bytes
of every copy into the staging ring at `buf_get`'s two non-own sites, split by the binding kind in `g_perf_bind` (so a
run with `SNX_ARCEUS_PERF_TIMES=1` set the kind and `--vk_buffer_stats=1` printed the line), the bytes of
`vk_buf_copy`'s staging copy, the writable copies (`o->org` and `o->ptr`), the patch runs, and every byte the GPU
thread adds to the command ring in `rec_push`.

The steady village window below is 600 presents from a 70 s run (`--profile=1 --vk_buffer_stats=1 --fullscreen=1`, the
village script), with the kind split from a second 45 s run (`SNX_ARCEUS_PERF_TIMES=1`, `--vk_buffer_stats=1`). The
first window of the 70 s run, before the village loads, has the ring at 50.7 MB and the staging at 7.1 MB, so the load
is the ring's.

| caller | bytes / 600 presents | per present | share of staging |
| --- | --- | --- | --- |
| vertex stream staging | 1,846.4 MB | 3.08 MB | 81.9% |
| constant buffer staging | 392.3 MB | 0.65 MB | 17.4% |
| index buffer staging | 14.1 MB | 0.023 MB | 0.6% |
| storage buffer staging | 1.6 MB | 0.003 MB | 0.07% |
| `vk_buf_copy` staging | 0 | 0 | - |
| writable staging | 8.9 MB | 0.015 MB | - |
| patch runs | 47.8 MB | 0.080 MB | - |
| command ring packets | 1,141.3 MB | 1.90 MB | - |

The staging sites total 2,254.4 MB a 600 presents, 3.76 MB a frame, and the ring adds 1,141.3 MB, 1.90 MB a frame. The
profile gives the split in time. In the unit 28 window the host `memcpy` was `ntdll+1684a0` 2.93% and `ntdll+167260`
1.05% of the ticks, 148 and 53 ms of a 10 s window with about 430 presents. The staging's 1.68 GB in those 10 s over
148 ms is 11.3 GB/s, the rate a sequential host copy reaches, so the first site is the staging copy. The ring's 0.92 GB
over 53 ms is more than the array copies alone carry, which fits packets whose structs are plain stores. So the staging
copy is the larger by about 2.5 times the ring in time, and within it the vertex streams are four and a half times the
constant buffers. The earlier 3.73% and 3.51% figures for `ntdll` were these two sites together.

The staging is the game's own per-frame data, not a runtime duplicate. `buf_get`'s `submit` reason, the entry's copy
being from the frame before, makes about 1,318 changed vertex copies a frame, and `perf-own` reports 3,525 KB staged a
frame in 0.775 ms of hash and copy. The ranges that stay the same are already own buffers: `perf-own`'s `own_same` reads
15.3 MB a frame with no copy, and the write tracking clears the rest. A vertex stream is re-staged because the game wrote
its bytes, so no binding type copies less. A direct GPU read of the guest's host memory is the only way to skip the
copy, and the runtime has none. The constant buffers are 17.4% and are the per-object blocks unit 31 already named,
not the owner of the `memcpy`.

The remaining question at this site is whether every vertex re-stage is the used bytes changing or the rounded window's
tail. `render.c` rounds a stream's length up to a power of two so that draws of a mesh's parts share one cache entry,
while only `exact` bytes are read by the shader. A tail that holds other, churning data would make the hash differ and
re-stage a stream whose used bytes did not change. A probe that hashes `exact` against the rounded `len` on the
`submit`-reason vertex copies answers it. If the tail is the cause, the binding and the copy take the exact bytes. If
not, the vertex staging is inherent upload and the busy-time lever moves to `render_draw` 5.5% and XXH3 2.8%.

Closed by this measurement: the command ring as the memcpy's owner (1.0 point against the staging's 2.9), the constant
buffer staging as the owner (17.4% of the staging), and the writable and patch copies (small). Do not retry further
dynamic constant buffers, the per-pass and per-draw descriptor split, or the per-family descriptor probe.

## The vertex re-stage is the used bytes, not the window's tail

The question above was whether the rounded window's tail re-stages a vertex stream whose used bytes did not change.
`render.c` rounds a stream's length up to a power of two, and `exact` names the bytes the draw actually reads, which
can be shorter. A temporary probe (built, run, reverted) answered it. At a `submit`-reason vertex copy of the rounded
path (`g_vk_probe_exact` set by `render.c` when the copy takes `len`, not `exact`), it hashed the first `exact` bytes
and the whole `len` and compared each with the previous copy of the same `(gva, len)` in a 2^17 table. It counted a
copy as tail-only when the exact hash held and the length hash differed, and as exact-changed when the exact hash
differed.

The run is the unit 30 source (the probe added, then reverted) over the steady village, 600 presents a window, 70 s
with `--vk_buffer_stats=1 --fullscreen=1` and the village script:

| rounded vertex re-stage | copies / 600 presents |
| --- | --- |
| total compared | 38,932 |
| tail only (exact same, len changed) | 18 to 19, under 1 MB |
| exact changed (used bytes) | 36,015 to 36,090, 221 MB |
| both hashes same | 2,826 to 2,898 |

The used bytes change on nearly every one of these re-stages. The tail changes in 18 of 38,932 copies, under a
megabyte, so it is not the cause and binding or copying the exact bytes would not remove the staging. These 221 MB are
only the streams whose `exact` is shorter than `len`. Most of the 1,846.4 MB of vertex staging in the split above is
streams whose `exact` is 0 or equal to `len`, that is a draw that reads the whole stream to its limit, where there is
no tail at all. The both-hashes-same copies (2,826 to 2,898, about 7% of the compared ones) are ranges the cache
dropped and staged again unchanged. They are not the tail and they are a few copies a frame.

So the vertex staging is the game's own per-frame vertex data, copied because the game wrote it, and no binding type
or copy size removes it. The vertex stream site is closed. The busy-time lever on the GPU thread now moves to the next
named blocks of its profile, `render_draw` 5.5% and XXH3 2.8%, each with small named pieces. Do not retry the vertex
stream staging as the memcpy's owner.

## The profile's named pieces, the staged hash, and the 32-bit index scan

A fresh 80 s village run on the unit 30 exe (`--profile=1 --vk_gpu_profile=1 --nvn_measure=1 --fullscreen=1`, the
village script) gave 3361 presents and steady `frame_ms` medians of 23.60 to 23.72 ms. The GPU thread is cpu 74.5%
(kernel 19.8), busy 75.6% (runtime 59.8, host 15.8), wait 24.4. The symbolized window from 60 to 70 s tops at
`render_draw` 5.20, the host `ntdll` `memcpy` 3.40, XXH3's long loop 2.87 plus its mix 0.22, `mem_mapped_run` 1.73,
`method_acts` 1.65, `buf_get` 1.55, `nvn_oplist_next` 1.41, `stage_set` 1.37, `gmmu_aliases` 1.28,
`write_pages_since` 1.26, `r3d_pending_flush` 1.22, `desc_set_cached` 1.14, `gmmu_l1_index` 1.02 and 0.82, and
`vk_buf_prefetch` 0.96 and 0.39. No single function is large, and most already carry a do-not-retry entry.

XXH3's pieces came from PERF-29 on the same exe (a frame): `hash_pages` at `buffer.c:2900` 2627 calls, 3812 KB and
0.296 ms, the staged path, and at `buffer.c:2898` 2495 calls, 2739 KB and 0.230 ms, the own path. The rest is small
(`mem_hash` 0.035, `pipe_entry` 0.029, the compute code 0.011). So `hash_pages` is the larger named piece, about
0.53 ms a frame.

The staged path's hash looks like work with no reader, because the bytes are copied into this frame's staging ring
whatever the hash says and a non-own entry has no own buffer to drop. A probe that skipped it for ranges under
`PATCH_MIN` removed the site (2627 calls fell to 18) and made the staging jump from 3812 KB to 26,990 KB a frame. The
hash is what counts identical frames, and after two of them a range becomes an own buffer whose pages are checked
without a copy. Reverted: the staged hash buys about 23 MB a frame of copies for 0.3 ms of hashing.

`render_draw`'s samples all resolve to the function start, because the profiler buckets a runtime pc by its `.pdata`
function. A temporary probe bucketed each runtime pc by 16 bytes and raised `PROF_TOP` to 400. In the same window the
named pieces were `draw_last_vertex` 1.64 (the index scan: 0.61 in the 32-bit path, 1.03 in the 16-bit path),
`render_draw`'s transform feedback preload and other lines 0.92, `draw_key` 0.12, `fs_key` 0.06, `tex_handle` 0.06 and
`draw_indices_prefetch` 0.06. The largest single piece is `draw_last_vertex`'s 32-bit loop. The disassembly shows the
16-bit loop already as SSE2 `pcmpgtd` over widened lanes, but the 32-bit max was written as a `u32` maximum, which
SSE2 cannot vectorize (its 32-bit compare is signed), so that loop stayed scalar and two-way unrolled.

The change takes a signed maximum in 32-bit lanes and ORs every kept value into a high-bit word. If a kept index has
bit 31 set the rare unsigned scalar loop runs, so the result is the same as before for every index. The compiler now
emits an 8-lane loop (checked in the disassembly). A second temporary pc probe measured `render_draw`'s in-range
samples at 2.90% of the ticks before and 2.29% after, a drop of 0.61 points, the scalar loop's own share. The clean
80 s run gave 3359 presents against 3361 and medians 23.79 against 23.72, so the cut (about 0.1 ms) is inside the
frame noise, while the scan's sampled CPU time is gone. `ctest` 293/293 (5 skipped).

## The next blocks, split by pc, and the mapped-run fast path

A fresh 80 s village run on the unit 34 exe with the temporary per-16-byte runtime profile (`PROF_TOP` 400) resolved the
next top GPU-thread blocks to single source lines. `maxwell3d_method` 1.73 is the method dispatch and is already tight:
the disassembly shows one `g_m3d_group[m]` load whose byte the compiler reuses for the dirty mask, and the plain path is
a few compares and a store. `vk_buf_prefetch` 1.61, with 1.25 in its step-1 index-slot load: the constant buffers' step
0 is issued before the whole vertex path and part of it is evicted before step 1. Moving the constant-buffer step 0 down
to step 1 (a temporary change) raised that slot load from 41 to 64 samples and left the frame at 41.8 FPS against 42.0,
so it was reverted; the early prefetch is what keeps about half the slots. `nvn_oplist_next` 1.38 is its header read and
is on the do-not-retry list. `mem_mapped_run` 1.52 splits as 0.25 at the eight-register prologue, 0.34 in two thread-local
resolutions, and 0.87 in the fast-path checks, because the slow path was inlined with the cached-run fast path.

The fix outlines the slow path as `mem_mapped_run_miss` and leaves the fast path a leaf that resolves the run cache
once. The per-pc profile then put `mem_mapped_run` at 1.32, a drop of 0.20 points (about 0.04 ms a frame). Four
alternating 60 s village runs of the two exes gave steady `frame_ms` medians 22.85 against 22.80 and frames 2618 against
2632, inside the run noise. The remaining top blocks are each small and mostly random-table bound: `slot_of` 1.04,
`write_pages_since` 1.25, `gmmu_run` 0.95 plus `gmmu_aliases` 0.79 and `gmmu_translate` 0.73, `desc_set_cached` 0.75,
and XXH3 about 2.5 in total.


## The per-CALL-op lookup, and what the reference model already guaranteed

The next GPU-thread block after unit 35 was `slot_of` (1.04% in the unit 34 profile, 0.94% on the unit 35
exe), one call per CALL op. A 1024-entry direct-mapped lookup cache in `NvnListStore` keyed by handle was
tried first and reverted: the village keeps about 9279 lists live, so the cache held only 18.5% of the
lookups and did not move `slot_of`.

The lookup was redundant. `nvnCommandBufferCallCommands` takes one reference on the target before it records
a CALL op, and `nvn_list_unref` gives that reference up only when the parent list is freed, so the target's
slot and its `NvnOpList` stay put for the parent's whole life. `NvnOpCall` now stores the target's
`NvnOpList*` beside its handle. The record fills it with `nvn_list_ref_get` (the same slot lookup that
`nvn_list_ref` already did), and the submit scan and the replay use it. The replay also stops taking
`lists_lock` per CALL op on the GPU thread. A hand-built op (host tests) leaves it NULL and falls back to
`nvn_list_find`.

A temporary per-16-byte profile of the GPU thread put `slot_of` at 0.94% of the ticks before and 0.06% after,
a drop of 0.88 points. The GPU thread's total CPU time did not move (two alternating profiled 70 s runs: cpu
70.5% against 70.3%, busy 74.7% against 76.0%), so the saved instruction time was hidden behind the thread's
25% wait and the frame stays GPU and present bound. Four alternating 60 s village runs gave steady `frame_ms`
medians 22.53 to 22.61 and 22.42 to 22.74 (base) against 22.23 to 22.31 and 23.67 to 23.71 (the second
change run had a 20 ms GPU pass, a machine outlier), and a clean 80 s run of the final exe gave 3548 presents
and medians 22.32 to 22.40. `ctest` 293/293 (5 skipped).

The lesson for the next block: a per-pc sample names where the thread is, not what bounds it. Removing a hot
line moves its samples and leaves the frame alone when the thread waits.

## What sets the frame, on the unit 36 exe

Unit 36 cut `slot_of` by 0.88 points and left the frame alone, and its note read that as "the frame stays GPU and
present bound". This section tests that reading with the pace and the GPU pass table. It holds the unit 36 exe
(`CCCAC48B`), the village script, and the same save. The GPU pass table is the only measure of the GPU's own work.
`nvn_measure`'s `gpu_ms` counts the CPU gaps between the submissions, so it is not the GPU's time.

| run | time | steady FPS | `frame_ms` median | `gpu_ms` | GPU passes |
| --- | --- | --- | --- | --- | --- |
| default `.ini` (`fps_limit=60`, `vsync=2`) | 70 s | 43.2 | 23.17 | 19.53 | 6.19 |
| `--fps_limit=0` | 70 s | 42.9-43.3 | 22.87-23.17 | 19.53-20.00 | 6.18 |
| `--fps_limit=0 --vsync=0` | 60 s | 44.7 | 22.19 | 18.51 | 6.14 |
| `--profile=1 --vk_gpu_profile=1` | 80 s | 42.7-43.2 | 23.16 | 19.62-19.70 | 6.25-6.27 |

Three readings. The display is not the bound: dropping the limit changes nothing and dropping vsync to immediate
adds about 1.5 FPS and 0.8 ms (22.99 to 22.19 ms), so the present path costs under a millisecond. The GPU is not the
bound: its passes are 6.14 to 6.27 ms a frame while the frame is 22 to 23 ms, and the pass table's span from the
frame's first pass to its last is 21.3 to 22.3 ms, nearly the whole frame. Most of that span is the gaps between
passes, and the larger part of the gap time is across a submission (of 8.78 ms of copy gaps and 7.01 ms of
barrier-only gaps, 6.15 ms and 6.34 ms are across a submission), so the GPU runs each of the frame's slices at once
and then waits for the recorder to submit the next. The GPU thread's own profile in the 80 s window is cpu
68.9% (kernel 14.8), busy 74.8% (runtime 60.3, host 14.5), wait 25.2%, so it records about 17 ms a frame and waits
about 5.8 ms for the GPU tail. The frame is the recording, and not the GPU and not the present. The unit 36 note
that read the frame as GPU and present bound is corrected here.

The recording's ~17 ms busy against the GPU's 6.2 ms is the headroom, and it is not one block. The symbolized GPU
thread tops at `render_draw` 5.61 points, XXH3's long loop 2.66, `nvn_oplist_append` 2.09, `method_acts` 1.67,
`buf_get` 1.45, `desc_set_cached` 1.41, `stage_set` 1.39, `write_pages_since` 1.33, `gmmu_l1_index` 1.27 and 0.68,
`gmmu_aliases` 1.15, `replay_list_at` 1.13, `pend_hit` 1.09 and `maxwell3d_method` 1.07, with the host `ntdll`
`memcpy` at 3.02 and 1.05 and `ucrtbase` at 1.03 and 0.64. The village records about 1890 draws a frame
(`nvn_measure` about 1.13 million draws over 600 presents), so the recording is about 9 µs a draw against the GPU's
3.3 µs, and the gap is the per-draw command work spread over these many small pieces. Every named block is under a
millisecond except `render_draw`, and the remaining cuts are the same diffuse CPU work that units 34 to 36 could not
turn into frames. To reach 60 FPS the frame must fall about 6 ms, which is more than any one of them and about equal
to the GPU's whole pass time, so the next real lever is structural: fewer or cheaper per-draw commands, or replaying
on more than one thread. That is a larger change and a decision for the user.

The next block named in the earlier record, `write_pages_since` (1.33) or XXH3 (2.66), is inside this. Both were
measured as inherent to the game's per-frame writes: the page stamp scan is already a leaf, group and page check
bounded by the range's pages, and the hash reads only pages a write touched (the write record keeps the rest). The
do-not-retry list stands: the GPU translation cache, the capture page walk by run, inlining `nvn_oplist_next`, the
write-record spans, the landing's scan and store, the staged hash removal, and the vertex staging as the memcpy's
owner.

## The structural lever, sized (unit 38)

This section sizes the two structural options before one is chosen, and codes nothing. It holds the unit 36 source, the
village script and the same save. Two read-only probes were built, run and reverted: a per-16-byte bucket of the GPU
thread's runtime samples (`PROF_TOP` 8192) and a per-draw census by primary target and kept state. The final exe was
rebuilt from clean source (sha `AA0E3DD5`), `ctest` 293/293 (5 skipped), no game process.

The frame budget of the unit 37 section stands. The GPU thread records about 17 ms a frame (busy 76% of a 22.5 ms
frame) and waits about 5.4 ms for the GPU tail, while the GPU's own passes are 6.2 ms. The village records about 1890
draws a frame, so the translation is about 9 µs a draw against the GPU's 3.3 µs. To reach 60 FPS the frame must fall
about 6 ms, so the recording must about halve. That is the number both options are measured against.

### Inside `render_draw`

`render_draw` is 5.7 points of the GPU thread's ticks in the 70 to 80 s window, about 1.3 ms of the 17 ms recording.
The per-16-byte profile splits it:

| piece | points | share of the recording |
| --- | --- | --- |
| `draw_last_vertex`, the index scan (16-bit `3102-3105` and 32-bit `3079-3081`) | 1.04 | 0.23 ms |
| the transform-feedback preload scan over the constant buffers (`3811-3813`) | 0.44 | 0.10 ms |
| the kept-path checks: `draw_key`, `fs_key`, `draw_shaders`, the vertex formats | 0.42 | 0.09 ms |
| the per-draw dynamic state: viewport, scissor, stencil, blend | 0.35 | 0.08 ms |
| the rest of the function, spread thinly across its setup | 3.47 | 0.78 ms |

The kept path already omits the redundant bindings. The pipeline is bound only when it changes (`render.c:3923`), the
descriptor sets only when a set or its dynamic offsets change (`g_dyn.sets`), and the draw keeps all of it while the
state holds. What remains is each draw's own data: the index range it reads, its dynamic state, its vertex stream
ranges and its command record. The largest single piece is the 16-bit index scan at about 0.8 points, and unit 34
already vectorized the index scan and recorded the 16-bit path as already SIMD (do not retry). A cheaper-command
scheme therefore has about 1.3 ms to win, and most of that is geometry and dynamic state, not removable commands.

### The draw census

One steady window of 600 presents, 1,135,272 draws (1892 a frame), 54.5% keep the last draw's shaders and pipeline
(the kept rate is against the immediately previous draw, whatever its target). The five largest primary targets hold
96% of the draws:

| target | kind | size | draws/frame | kept |
| --- | --- | --- | --- | --- |
| `43ac64000` | color | 64x64 | 333 | 0% |
| `43b270000` | depth only | - | 489 | 80% |
| `4401e0000` | depth only | - | 518 | 37% |
| `440e90000` | color | 1920x1080 | 262 | 88% |
| `43ae70000` | depth only | - | 217 | 83% |

The rest are small targets, a handful of draws each, one more 1920x1080 color target at 39 draws a frame and 52%
kept. So the frame groups into a few passes. Three depth-only targets carry 1224 draws a frame, 65% of the total, and
keep the previous state 37 to 83% of the time. One 64x64 color target carries 333 draws a frame and keeps none, so
every draw there changes its shaders or pipeline from the previous draw. The main 1920x1080 color pass carries 262
draws and keeps 88%.

The grouping says the draws are not scattered, and most of them keep the state. The remaining cost is the translation
of each draw's own registers, buffers and command record, which batching cannot merge because consecutive draws still
read different vertex, index and constant data. This closes the "fewer per-draw commands" option as a way past the
plateau. The kept path is already there, and the residue is the per-draw data.

### The options, and the decision

Option A, replay the command list on more than one thread. The recording is one GPU thread walking the op list,
translating each method and recording each draw. Its 17 ms against the GPU's 6.2 ms is the whole gap. Halving it would
put the frame near 15 ms and reach 60 FPS. It is a new subsystem: the op list and the register state it carries are
sequential, so a split needs a break in the stream (a fence or a present) or a replay of each chunk from a saved
register state, and the shared caches (the GPU memory translation, the buffer and page caches, the write tracking)
need per-thread partitions or locks. The risk is to the picture and to the submission order. It is multi-session.

Option B, fewer or cheaper per-draw commands. The kept path already skips the unchanged pipeline and sets, and the
residue is about 1.3 ms a frame with no piece above 1 point. It cannot reach the 6 ms the frame needs. Low payoff.

Option C, accept the ~44 FPS plateau and record the recording as inherent. This does not meet the 60 FPS target.

Only A can pass the plateau. It is larger than about 300 lines and a new runtime layer, so this unit codes nothing and
asks the user whether to start it.
