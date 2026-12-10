<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
<!-- Copyright 2026 the NXAevora contributors -->

# Documents

The notes of NXAevora, by subject.

## Guides for contributors

- [engine-build.md](build/engine-build.md): how ScarletNX is built on Windows in MSYS2 CLANG64.
- [runtime-changes.md](build/runtime-changes.md): the list of the changes in the vendored ScarletNX. Kept up to date.
- [CREDITS.md](CREDITS.md): the projects and works that NXAevora uses, and their licenses.

## Specifications

These documents tell how the engine works now. They come from the code. The state of a part changes over time, so each document keeps it in a "Current state" section.

### engine

- [overview.md](dev/engine/overview.md): what NXAevora Engine is, the program flow, the commands, the settings, the folder map and the build.
- [aot-recompiler.md](dev/engine/aot-recompiler.md): the input, the stages, the output, the dispatch table, the JIT fallback and the hints.
- [nvn-vulkan.md](dev/engine/nvn-vulkan.md): the two NVN paths, the host objects, the command lists, the frame job, the replay and the shaders.
- [arceus-timing.md](dev/engine/arceus-timing.md): the elapsed-time clocks of the game and the hook groups that follow the frame step.
- [motion-vector.md](dev/engine/motion-vector.md): the base motion-vector stage: the scene and camera matrices, the camera and object vectors, the links, the scene rectangle, the projection and the GPU time.
- [temporal-anti-aliasing.md](dev/engine/temporal-anti-aliasing.md): the temporal anti-aliasing pass (`taa`), with the jitter, the resolve, the options, the views and the viewport gate.
- [ai-upscaling.md](dev/engine/ai-upscaling.md): the upscaler step (FSR, XeSS and DLSS), with the contract, the hand-over, the device needs and the self-test.
- [ambient-occlusion.md](dev/engine/ambient-occlusion.md): the ambient occlusion pass (XeGTAO), with the settings, the passes, the fog fade and the G-buffer normal.
- [foliage-light.md](dev/engine/foliage-light.md): the foliage light pass, with the settings, the pixel selection, the sun visibility, the debug views and the open points.
- [color-grading.md](dev/engine/color-grading.md): the colour grade of the game's look, with the Visuals settings, the correction, the look matrix and the open points.
- [volumetric-fog.md](dev/engine/volumetric-fog.md): the volumetric fog pass, stage 1, with the settings, the capture and the mute, the froxel passes, the debug views and the open points.
- [arceus-pass-census.md](dev/engine/arceus-pass-census.md): the read-only frame pass census and its log lines.

### ui

- [engine-menu.md](dev/ui/engine-menu.md): the design of the engine menu (the in-game UI base, the frame, the theme, the components, the motion and the migration).

The launcher specification comes later.

## Records

These files are the notes of investigations, analysis results, plans and reviews made during the development, mostly by
AI agents. They are kept as history. They are not a specification and can be out of date.

### analysis

- [jit-analysis.md](records/analysis/jit-analysis.md): why the game reached code that the AOT module lacked.
- [stutter-analysis.md](records/analysis/stutter-analysis.md): the short stops of the game. Stopped by the user.
- [crash-analysis.md](records/analysis/crash-analysis.md): the crash of 2026-10-31. The cause is not found.
- [busy-time-analysis.md](records/analysis/busy-time-analysis.md): the CPU busy time of the steady village and the
  frame's owner, with the levers tried and the structural option they lead to.
- [parallel-replay-design.md](records/analysis/parallel-replay-design.md): the design of Option A, replaying a frame
  job's op stream on more than one thread. A proposal, not coded.
- [recompiler-comparison.md](records/analysis/recompiler-comparison.md): why the TotK and Savage Wind recompiles reach
  a higher frame rate, the architectural difference from the ScarletNX replay path, and what it means for the 44 FPS
  plateau.

### archive

- [imgui-review.md](records/archive/imgui-review.md): the review of the ImGui patches 0013 to 0019.
- [controller-keyboard-review.md](records/archive/controller-keyboard-review.md): the review of patch 0016.

### fs

- [phase7-plan.md](records/fs/phase7-plan.md): the plan of phase 7 (decrypted game files and a file layer for mods), with
  the inventory, the input layout and the PR units. In progress.

### game

- [arceus-timing.md](records/game/arceus-timing.md): the change of the game's fixed 1/30 second clocks to the elapsed
  time of the frame above 30 FPS, with Discord presence, the play set (`SNX_ARCEUS_PERF_*`) and the scene scale.

### graphics

- [nvn-plan.md](records/graphics/nvn-plan.md): the five stages of phase 6, NVN on the host drawn with Vulkan.
- [nvn-design.md](records/graphics/nvn-design.md): the design of the host NVN layer and its decisions. Active.
- [nvn-unobserved.md](records/graphics/nvn-unobserved.md): the plan for the NVN functions and values that no scene called
  (coverage, selftest, execution test, steps 4-u1 to 4-u4). Active.
- [nvn-coverage.md](records/graphics/nvn-coverage.md): one row for each NVN function the game resolves. Made by
  `tools/nvn_coverage.py`. Active.
- [nvn-calls.md](records/graphics/nvn-calls.md): the NVN functions that one run called, with the call counts.
- [nvn-survey.md](records/graphics/nvn-survey.md): the survey of stage 1, what ScarletNX had for NVN.
- [graphics-path-plan.md](records/graphics/graphics-path-plan.md): the plan for Option C, the memory path, the direct
  draw path and the frame overlap. C0, C1a and C2's slices done, C1's host import tried and closed, the larger direct
  draw entry closed as measured small.
- [c0-frame-timeline.md](records/graphics/c0-frame-timeline.md): C0's frame timeline. The transform feedback end and
  the report counter costs 7 ms of the 22.6 ms village frame, and the first change is a direct report write.
- [c1a-report-direct.md](records/graphics/c1a-report-direct.md): C1a's direct report write. The steady frame falls
  by about 1.6 to 2 ms, not 7, because the release queue was only part of the report op.
- [c2-batch-reports.md](records/graphics/c2-batch-reports.md): C2's first slice. The made-up report writes skip the
  Maxwell method words, and the four transform feedback count reports go as one 16-byte write, about 0.45 ms.
- [c2-draw-send-split.md](records/graphics/c2-draw-send-split.md): C2's draw send split. The renderer call is 18.3 ms
  of the 26.0 ms recording and the bind send is mostly its flush, so C2's larger direct entry is closed.
- [c1-host-import.md](records/graphics/c1-host-import.md): C1's host import of the memory pools, tried and closed. It
  costs 0.4 to 0.5 ms a frame because it moves the stable ranges out of device-local memory.
- [prep-worker-plan.md](records/graphics/prep-worker-plan.md): the plan for the user's Option A, the prep workers. The
  named variants are measured closed, so the lever is the per-draw preparation moved to workers behind a small input
  snapshot. Slice 1 sizes the snapshot and decides whether to build the worker.
- [prep-worker-split.md](records/graphics/prep-worker-split.md): slice 1's sizing probe. The input-only part is 8.2 to
  8.9 ms of the 12.5 to 13.4 ms renderer call, about two thirds, and the candidate snapshot is 2361 bytes a draw at
  0.046 us to copy. Go to the worker, on the user's decision.
- [prep-worker-const-data.md](records/graphics/prep-worker-const-data.md): slice 1.5's constant data probe. A draw
  binds about 8.9 KB of constant data, 16.8 MB a frame, so the worker reads it from guest memory under the replay's
  order at the deferred-flush points and does not copy it. The register snapshot stays 2361 bytes.
- [prep-worker-window.md](records/graphics/prep-worker-window.md): slice 1.6's run-ahead probe. The producer's work
  between two draws is 4 us against an 8 us render, and the next draw's constant writes hit the previous draw's used
  ranges on 0.21 percent of draws, so the worker can run ahead and only wait on a real conflict.
- [prep-worker-shadow.md](records/graphics/prep-worker-shadow.md): the worker's first stage. A new default-off setting
  renders each draw from a shadow copy of the channel inputs. The draw counts and the picture match the live channel
  within the run-to-run noise, so the call can move to a worker next.
- [prep-worker-thread.md](records/graphics/prep-worker-thread.md): the worker's second thread, tried and closed. The
  draws match the serial path but the frame falls from about 46 to about 25 FPS; the two ordering waits are not the
  cost, so the draw is not hidden and the shape cannot win as it stands. Reverted.
- [recorder-ring-plan.md](records/graphics/recorder-ring-plan.md): the plan for the remaining structural lever. Two
  recording producers, each on its own ring, put their commands back in the op order with a sequencer, so neither
  holds `vk_lock` across a draw. Not code. The user decides before the first slice.
- [recorder-ring-sizing.md](records/graphics/recorder-ring-sizing.md): slice 3.0's read-only sizing probe. A draw
  emits about 9 packets and 1.22 KB, about 17,800 packets and 2.33 MB a frame, and a merge decision costs under
  1.4 ns. The merge is far below the 8 us render, so the plan continues to the one-producer sequencer.
- [recorder-ring-sequencer.md](records/graphics/recorder-ring-sequencer.md): slice 3.1's one-producer sequencer. A
  default-off setting tags each packet with a 32-bit draw sequence and the consumer applies the ring in order, with a
  16-byte header so the default path is byte-identical. The frame and picture are unchanged and no packet is out of
  order.
- [recorder-ring-worker.md](records/graphics/recorder-ring-worker.md): slice 3.2's whole-draw worker, tried and
  closed. The worker on its own ring and the GPU recorder's merged consumer deadlocked in the draw path: a `vk_lock`
  holder waits on the recorder's drain while the drain waits for the worker's draw. The code was reverted; the kept and
  cache split of slice 3.3 is the prerequisite.
- [recorder-ring-kept-split.md](records/graphics/recorder-ring-kept-split.md): slice 3.3's design. The GPU thread keeps
  the kept decision, the pass and the binding state, and the worker runs only the input-only preparation with no
  `vk_lock` and no pass. The draw is queued as a packet parameterised by its prep and resolved by the recorder thread.
  3.3a, the by-value kept state behind `nvn_draw_split`, is built and measured there, as is 3.3b-a, the per-producer
  writable list and staging ring. Its buffer lookup sizing finds about 2.5 ms of host work in the own and staged paths.
- [buffer-cache-plan.md](records/graphics/buffer-cache-plan.md): the plan for the lever the buffer lookup sizing
  leaves. The GPU thread keeps the cache, the own buffers and every command. The prep worker reads and hashes a draw's
  ranges and stages the changed ones, and the GPU thread commits the result under a short cache lock. Not code. The
  user decides before slice 4.2, the measured layer.
- [shader-analysis.md](records/graphics/shader-analysis.md): the shader programs that ScarletNX did not translate.
- [present-alpha.md](records/graphics/present-alpha.md): the HUD ghosting with Mailbox and Immediate. Fixed.
- [upscaler-selftest-runs.md](records/graphics/upscaler-selftest-runs.md): the history of the upscaler self-test's single runs.

### input

- [input-analysis.md](records/input/input-analysis.md): how the keyboard and mouse reach the game, and the native input plan.
- [camera-analysis.md](records/input/camera-analysis.md): the path of the right stick to the camera. Paused.

### ui

- [engine-ui-plan.md](records/ui/engine-ui-plan.md): phase 7.5, the move to the NXAevora Engine, the CLI and the new in-game
  UI that replaces Dear ImGui and the old UIs. Active.
- [imgui-plan.md](records/ui/imgui-plan.md): the old plan of the in-game Dear ImGui windows. Replaced by `engine-ui-plan.md`.
