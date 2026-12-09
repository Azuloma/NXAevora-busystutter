/* SPDX-License-Identifier: GPL-3.0-or-later
   Copyright 2026 the ScarletNX contributors */
/* A deep copy of a GPU channel's replay state, for replaying one frame's command lists on more than one thread
   (docs/records/analysis/parallel-replay-design.md). The copy owns the channel's two heap buffers, so the original
   and the copy can carry different inline indices and inline-to-memory data. */
#ifndef SNX_GPU_CHANNEL_COPY_H
#define SNX_GPU_CHANNEL_COPY_H
#include "nx/gpu/gpu.h"

typedef struct GpuChannelCopy GpuChannelCopy;

/* A copy of src's whole state, its two heap buffers included. NULL when memory is out. */
GpuChannelCopy* gpu_channel_copy_make(const GpuChannel* src);
/* The copy's channel, for a replay host that writes it. */
GpuChannel* gpu_channel_copy_state(GpuChannelCopy* copy);
/* Makes dst hold the copy's state, taking its buffers, and frees dst's own. The copy is empty after (free it with
   gpu_channel_copy_free). */
void gpu_channel_copy_commit(GpuChannel* dst, GpuChannelCopy* copy);
void gpu_channel_copy_free(GpuChannelCopy* copy);

#endif
