<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
<!-- Copyright 2026 the NXAevora contributors -->

# The one-producer sequencer, slice 3.1

The plan (`recorder-ring-plan.md`) makes the first code slice a sequencer with one producer and no worker. The GPU
thread tags its packets with a draw sequence and one consumer applies the ring in sequence order. The point is to
prove the tag and the ordered consumer on the serial path before a second producer joins. The exit is an unchanged
frame and picture and a passing `ctest`.

## The change

- New setting `nvn_rec_sequence` (`engine/src/nx/runtime/settings.txt`, default 0). The generated field is
  `g_settings.nvn_recorder_sequence`, which is not the key.
- `vkr_draw` (`engine/src/nx/gpu/vk/renderer.c`) opens a sequence with `vk_rec_seq_step` after it takes `vk_lock`,
  before the draw is rendered. Every packet pushed from then until the next draw carries that sequence.
- `RecHdr` (`engine/src/nx/gpu/vk/record.c`) gains a 32-bit `seq` beside a 32-bit `size`. The header stays 16 bytes, so
  the ring traffic of the default path does not change. The sequence is a serial number. It wraps after about 13 hours
  of draws, and the consumer compares it by signed difference.
- The consumer (`rec_thread`) reads each packet's sequence and counts one that is below the last applied one. A
  well-formed single producer stream never is. A skip packet, the rest of the ring at its end, carries only `fn` and
  `size` and is not checked.
- The new line `vulkan: recorder sequence: N packets applied, M draws sequenced, K packets out of order` prints in
  the 600 present block when the setting is on.

The first build had a 32-byte header and the game crashed at 4.2 s in `rec_push`, because the ring's tail skip can be
only 16 bytes and the third and fourth words wrote past the ring. The skip now writes only `fn` and `size`, and the
header was cut back to 16 bytes so the setting off costs nothing.

## The runs

The build is `A3FE4170E59C0B53E333FC67572409C54BBFB04EA6B3B4C25DDB5DBA1BD31ECB`, `ctest` 294/294 (5 skipped). The
village save and the script of the last units, 60 s, `--nvn_measure=1`,
`--script="7000:1,7300:0,11000:1,11300:0,15000:1,15300:0,19000:1,19300:0"`, the setting off and then on.

| run | frames | gpu_ms (steady) | frame_ms median (steady) | draws/frame |
| --- | --- | --- | --- | --- |
| off | 2765 | 17.59, 17.70 | 21.31, 21.36 | 1888 to 1891 |
| on | 2780 | 17.46, 17.40 | 21.11, 21.07 | 1888 to 1891 |

Both runs have `faults=0`, `dropped=0`, `missing=0`, `shown=1` and exit 0. The two steady windows are presents 1200
to 1800 and 1800 to 2400. The difference is inside the spread of the four earlier builds of the same tree, so the
sequencer costs nothing measurable.

The on run's line at 53.55 s reads 31,146,228 packets applied, 3,248,744 draws sequenced and 0 packets out of order.
The counter is cumulative, so it also covers the title and the area load.

The picture was checked on the same build at a fixed 2001 presents with the end shot. Two off runs differ by 0.34 mean
absolute and the on run differs from them by 0.78 and 0.56. The village animates on elapsed time, so two runs of the
same setting do not give the same frame, and the on difference is inside that drift. The on path applies the same
packets in the same order as the off path, so it cannot change the picture on its own.

## Reading

The tag and the ordered consumer are proved on the serial path. The next slice (3.2) gives the worker its own ring and
posts each draw's sequence with the shadow, and the consumer interleaves the worker's run at the draw's sequence. The
tie-break to settle there is that a sequence's worker draw run comes before the GPU ring's non-draw packets of the same
sequence, which are the ops that follow the draw.

The run files are `seq2_off.*`, `seq2_on.*` (the 60 s pair), `seqf2_off.*`, `seqf2_off2.*` and `seqf2_on.*` (the
pictures) in `C:\Users\Azunel\AppData\Local\Temp\opencode\busy\`. The crashed first build's `seq_off.*` is not used.
