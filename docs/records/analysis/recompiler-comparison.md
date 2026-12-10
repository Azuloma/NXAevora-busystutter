<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
<!-- Copyright 2026 the NXAevora contributors -->

# Recompiler comparison, the FPS gap

Subject: why the TotK and Savage Wind recompiles reach a higher frame rate than NXAevora Engine on the same class of
hardware. Sources are the projects' own documents, read on 2026-12-10:

- TotK Recomp, <https://github.com/valentderah/totk-pc-recomp>, `docs/architecture.md` and the README.
- Savage Wind Recomp, <https://github.com/revivedx/savagewindrecomp>, the README and the progress pages.
- LAS Recomp, <https://github.com/peiikai/LASRecomp>, the README. Savage Wind builds on it, and TotK takes its CPU
  lifter and Vulkan experience from it.
- NXAevora, `docs/dev/engine/nvn-vulkan.md`, `docs/dev/engine/aot-recompiler.md` and
  `docs/records/analysis/busy-time-analysis.md`.

This is analysis, not a specification. It explains a measured gap. It does not change the runtime.

## The short answer

They are not the same architecture. NXAevora is ScarletNX, which keeps the Switch GPU at the level of the Maxwell 3D
driver and replays NVN into Maxwell methods that the Vulkan renderer then decodes. The two Zelda ports translate NVN
directly into Vulkan command buffers, overlap the replay with the game's own thread, import the game's memory pools
instead of copying them, and reuse per-draw state more aggressively. Their frame time is lower because their replay
path is thinner and runs beside the game, not because their guest CPU code is faster. The measured NXAevora frame is
the GPU thread's recording, about 17 ms, while the GPU's own work is about 6 ms and the present under 1 ms. The
bottleneck is CPU work in the replay.

## The two families

### NXAevora (ScarletNX)

- The native NVN path records the game's NVN calls into an op list (`nvn_cmdlist.h`). The GPU thread replays each list
  into Maxwell 3D methods (`nvn_replay.c`), and the Maxwell backend decodes those methods and records Vulkan draws
  (`engine/src/nx/gpu/maxwell/`, `engine/src/nx/gpu/vk/`).
- The replay is one GPU thread, one frame job at a time. The game waits for the frame at its sync points. Unit 50 tried
  a parallel replay and closed it, and an off-thread texture staging for the load was measured and reverted.
- Shaders are prepared ahead of play by default (`prepare_shaders` 2, "Before starting"), so first-use shader
  translation is not the main hitch. The load hitch is texture upload and the game's own unpack.
- Imported memory pools are refused (`nvn-native: imported memory pool not supported`), so the game's unified memory is
  copied or mirrored. A first texture upload hashes the staged range and then copies it, which reads a large range
  twice.
- The guest CPU path is LLVM IR with register promotion to locals at O1 and above (`ir_promote_registers`), and the
  kernel models the three application cores with preemption. The guest CPU side is not the measured bottleneck.

### TotK, Savage Wind and LAS

- The NVN front end records the game's command buffers, as NXAevora does. At `QueueSubmitCommands` the recorded
  commands are replayed into Vulkan command buffers directly (`vk_exec*.c`). There is no Maxwell register decode
  between NVN and Vulkan. LAS Recomp, which Savage Wind builds on, describes its renderer the same way, an own NVN
  layer on Vulkan with an own Maxwell shader translator.
- `sync_ahead` is on by default. The game builds frame N+1 while the GPU still runs frame N, with guards for the
  memory the in-flight frame reads. The replay can also move off the submitting thread, a recorder thread can make the
  Vulkan calls, and a large submission can be split into chunks. The chunked replay and the replay thread are off by
  default, so the default is still a sequential replay, but it overlaps the game.
- Shaders are translated and compiled ahead of play (29,587 variants for TotK 1.4.3), and the pipelines seen in play
  are built at boot. `VK_EXT_graphics_pipeline_library` fast-links the rest, and an optimised pipeline replaces the
  fast one in the background.
- Memory pools are imported as host memory (`VK_EXT_external_memory_host`) with a shadow fallback. A write watch
  uploads only the pages the CPU wrote before a replay, and a change mask records which words a GPU write changed.
- Per-draw work is cached. A draw that repeats its program, bound state and textures reuses the previous draw's
  shaders and descriptor sets, uniforms are snapshotted or overlaid, and descriptor sets are written through update
  templates.
- The guest CPU is lifted to C with the hot general and vector registers in C locals, and the kernel models the three
  cores with preemption and a spin gate. This matches NXAevora's approach in effect, so it is not the source of the
  gap.

## What is the same

- Both lift or recompile the guest CPU ahead of play and run it natively.
- Both model the Horizon three-core scheduler with preemption.
- Both record the game's NVN command buffers and replay them later.
- Both prepare shaders ahead of play, though TotK also prepares pipelines and NXAevora loads the pipeline cache of
  earlier runs.

These shared pieces are not where the frame goes. The difference is the graphics execution model, the CPU and GPU
overlap, and the memory path.

## Why they reach a higher frame rate

1. **A thinner replay path.** TotK and Savage Wind turn NVN commands into Vulkan commands. NXAevora turns them into
   Maxwell 3D methods and then decodes those into Vulkan. Each draw pays for the extra register-level layer. The
   measured 1,450 to 1,745 lists and the per-draw descriptor and bind work in `busy-time-analysis.md` are the cost of
   this layer.
2. **Overlap instead of serialisation.** TotK's default lets the game build the next frame while the GPU runs the
   current one. NXAevora's GPU thread replays and presents one frame before the game advances to the next, so the
   replay and the game's own threads take turns rather than overlap. The unit 50 parallel replay showed the replay's
   chunk chain is a dependency chain, but TotK overlaps at the frame level, not inside one submission.
3. **Imported memory and change tracking.** TotK avoids copying the game's pools and uploads only changed pages.
   NXAevora refuses imported pools, and its first texture upload reads the staged bytes twice (hash, then copy). The
   406-texture, 160 MB load frame is where this hurts most.
4. **Per-draw caching.** TotK reuses descriptor sets and shaders across repeated draws, snapshots uniforms, and uses
   pipeline libraries. NXAevora has many targeted fixes, recorded in `busy-time-analysis.md`, but the repeated
   descriptor writes and bind lookups remain a large share of the recording.
5. **A more mature optimisation effort.** TotK has 1,902 commits and Savage Wind is built on LAS Recomp and TotK.
   NXAevora has 50 units on a driver-level engine. The Zelda ports also spend their optimisation budget on this exact
   path, and they target 60 fps and above as a feature.

## What this means for the 44 FPS plateau

The steady village at about 44 FPS is the ScarletNX replay path's structural cost, not the GPU (about 6 ms) and not the
game's own streaming. Closing that gap to the Zelda ports would mean replacing the Maxwell-method replay with a direct
NVN-to-Vulkan execution path and adding frame-level overlap and pool import. That is a new graphics execution layer,
not a tuning change. It is far above the 300-line threshold in `AGENTS.md` and needs a user decision before any code.

The smaller lever already identified, fusing the texture change hash into the staging copy, only shortens the area
load. It does not raise the steady frame rate, because the steady frame is the replay's per-draw recording.

## Caveats

- The games differ. Pokémon Legends Arceus, Tears of the Kingdom and Breath of the Wild have different draw counts,
  shader sets and streaming behaviour, so their FPS numbers are not directly comparable.
- The Zelda ports also ship upscalers, dynamic resolution and frame generation. Those hide cost but do not change the
  CPU-side replay finding.
- The claim about the direct path is from the projects' own architecture documents, not from reading their code line by
  line. The comparison is at the level needed to choose the next NXAevora lever.
