<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
<!-- Copyright 2026 the NXAevora contributors -->

# C1, the host import of the memory pools, tried and closed

C1 of the Option C plan (`graphics-path-plan.md`) is the memory path, and its second mechanism is a direct host import
through `VK_EXT_external_memory_host`. This unit built that import first, as the plan's user decision 3 allows, measured
it against the staging path on the same build, and closed it: it is slower here.

## What was built

The device offers the extension (`RTX 2060 SUPER`, Vulkan 1.4.357, `minImportedHostPointerAlignment` 4096). Behind a new
setting `nvn_pool_mirror` (default 0), the NVN front end registered each normal memory pool's pitch range
`[gpu_address, gpu_address + size)` with the host address of its storage at `MemoryPoolInitialize` and removed it at
`MemoryPoolFinalize`. On the first buffer read in a pool, the renderer made a `VkBuffer` over that storage with
`VkImportMemoryHostPointerInfoEXT` (host allocation, a host-visible coherent memory type) and kept it until two frames
after the pool went. `buf_get` returned the pool's buffer at the range's offset when no pending result or queued release
covered the range and the offset met the binding's alignment, so no hash and no copy happened for it. Everything else,
including the own-buffer path, stayed as it is.

The code was reverted after the runs. `nvn_pool_mirror` and its registry are not in the tree.

## The measurement

Two interleaved 60 s village runs on one build (sha `9A2A17CB...`), the same save and script as C1a
(`7000/11000/15000/19000` A), `--nvn_measure=1`, end shots. `nvn_pool_mirror` on in one, off in the other. The steady
windows after the load (the last two `nvn-measure` lines, 600 presents each):

| run | `nvn_pool_mirror` | frame median | `gpu_ms` | FPS (last windows) | draws |
| --- | --- | --- | --- | --- | --- |
| `c1m_off1` | 0 | 21.608, 21.448 ms | 18.058, 17.874 | 46.1, 46.6 | 1,136,817; 1,135,597 |
| `c1m_on1` | 1 | 21.960, 22.003 ms | 18.839, 18.271 | 45.3, 45.6 | 1,136,965; 1,135,317 |

The import costs about 0.4 to 0.5 ms a frame, or about 1.3 FPS, and `gpu_ms` rises with it. `faults=0`, `dropped=0`,
`missing=0`, `shown=1` in every frame line. The end shots differ by 1.12 mean absolute, which is the village's own
motion between the two run ends and not a picture fault (the draws agree within 0.02 percent).

## Why it is slower

The own-buffer path already keeps a stable range in device-local memory, read by the GPU at full speed, and its checks
are cheap when nothing wrote it. Importing the whole pool replaced those reads with reads of the game's host memory over
PCIe for the lifetime of the pool, because a new range never reached the own path and no cached entry was made. The CPU
savings, the hash and the copy of the ranges that would have staged (about 3.8 MB a frame), do not cover that. The
`gpu_ms` rise shows the cost is on the GPU side, not only in the recording.

So a memory path that wins must leave the stable, device-local data where it is and use the imported (or mirrored) host
bytes only for ranges that would stage, which are the streaming constants and dynamic vertices: about 0.3 ms of hash
and 0.3 ms of copy a frame at the C1a measurement, below C1's 2 ms exit. The larger C1 lever is the own path's page
hash (about 16 MB, about 1 ms a frame), which a per-pool mirror does not remove unless it also replaces the own buffer,
and then the GPU reads host memory as here.

## Next

The host import as a blanket pool path is closed. The remaining C1 candidate is a staged-only import or mirror that
keeps the own path, or a write-record path that drops the own hash without moving its data, and the next larger work is
C2, the direct draw interface. `nvn_report_direct` stays on.
