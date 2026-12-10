<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
<!-- Copyright 2026 the NXAevora contributors -->

# The prep worker's second thread, tried and closed

Stage 2 of `prep-worker-plan.md` was built: when `nvn_draw_worker` is on, a worker thread runs each draw's
`vk_render_draw` from the shadow channel that stage 1 (`prep-worker-shadow.md`) proved faithful, while the GPU thread
decodes the next ops. The draws came out the same, but the frame fell from about 46 to about 25 FPS, so the code was
reverted and this file records why the shape cannot win as it stands.

## What was built

- One worker thread, started on the first dispatch. A posted draw carries its arguments and the GPU thread's frame
  slot; the worker binds that slot (`vk_frame_slot_bind`) and the GPU thread's recorder (it does not call
  `vk_rec_worker_bind`), so the command stream stays one chain.
- The GPU thread gathers the draw inputs into the shadow (moved from stage 1 to `gpu/vk/draw_worker.c`), posts the
  draw, and returns once the worker holds `vk_lock`; every later recording on the GPU thread then follows the draw.
- The worker holds `vk_lock` across the whole draw. A CPU write to guest memory (`vkr_before_write`, which constant and
  inline-to-memory uploads pass through) waits for a posted draw, so the draw reads the bytes it was flushed with. The
  shadow's transform feedback counters are merged back into the channel at the next gather, keeping only the bits the
  draw changed so the producer's later writes survive.
- The worker's submissions move the 1 ms slice clock (`g_sub_ns`) as the GPU thread's do; without that, `vk_frame_check`
  submitted a slice at every draw. That fix is not the one this file is about: the frame stayed slow with it.
- `ctest` 294/294 (5 skipped) before the runs.

## The runs

The village save and the usual script, 45 s, `--nvn_measure=1`, on a clean build. The baseline column is the same exe
with the setting off.

| run | worker | frames | steady `perf:` FPS | notes |
| --- | --- | --- | --- | --- |
| off | 0 | 1962 | 45.6 to 46.2 | baseline |
| on | 1 | 1422 | 24.5 to 25.6 | first worker build |
| on | 1 | 1451 | 24.5 to 25.6 | with the slice clock fix |
| on | 1 | 1398 | 23.6 to 23.8 | guest-write drain disabled |
| on | 1 | 1536 | 28.1 to 28.4 | guest-write drain and start wait disabled |
| off | 0 | 2082 | 46.2 to 47.0 | reverted tree, after the runs |

Every worker run had `faults=0`, `dropped=0`, `missing=0`, `shown=1`, and 1892 to 1895 draws a frame, the same as the
baseline. The picture was not checked separately: the draw counts and the run line are with the serial path, and the
frame is slower regardless.

## Reading

Disabling the two ordering waits that the worker needs (the guest-write drain and the wait for the worker to take
`vk_lock`) recovers only about 3 FPS. The loss is therefore not the waits: the worker's draw is not hidden behind the
GPU thread's between-draw work. The producer's window between two draws is about 4 us (`prep-worker-window.md`) and the
render is about 8 us. For the worker to hide the render the producer must run its 4 us while the worker renders the
previous draw. In these runs the worker did not run ahead: the per-draw time grew by about the render's own length, so
the frame roughly doubled. The two candidates the numbers cannot separate are the scheduler not running the worker
during the producer's short bursts, and the worker reading the 16 KiB shadow cold on its own core.

The shape also holds `vk_lock` across the whole draw, so nothing else can record or land while the worker renders. In
the serial build that is one thread and the lock is released between draws, where the release and guest threads get
their turns. Here the two recording threads hand the lock back and forth per draw.

## Decision

Closed. The worker is not a win on this shape. A version that can run the two recording threads at once would need the
recorder ring to take producers out of order and put the commands back in the op order itself (a sequencer), so that
neither thread holds `vk_lock` across a draw. That is a new design, not this unit. The code was reverted; the stage 1
shadow render (`prep-worker-shadow.md`) stays behind `nvn_draw_worker`, default off, as it ends correctly on the GPU
thread. The steady village is back to about 46 FPS and `gpu_ms` 17.9 on the current build.
