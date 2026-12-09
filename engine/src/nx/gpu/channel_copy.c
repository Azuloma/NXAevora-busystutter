/* SPDX-License-Identifier: GPL-3.0-or-later
   Copyright 2026 the ScarletNX contributors */
#include "nx/gpu/channel_copy.h"
#include <stdlib.h>
#include <string.h>

struct GpuChannelCopy {
    GpuChannel ch;
    u32* inline_indices;
    u8* i2m_buffer;
};

GpuChannelCopy* gpu_channel_copy_make(const GpuChannel* src) {
    GpuChannelCopy* copy = (GpuChannelCopy*)calloc(1, sizeof *copy);
    if (!copy) return NULL;
    copy->ch = *src;
    copy->ch.inline_indices = NULL;
    copy->ch.i2m.inner_buffer = NULL;
    if (src->inline_indices && src->inline_cap) {
        copy->inline_indices = (u32*)malloc((size_t)src->inline_cap * sizeof *copy->inline_indices);
        if (!copy->inline_indices) {
            free(copy);
            return NULL;
        }
        if (src->inline_n) memcpy(copy->inline_indices, src->inline_indices, (size_t)src->inline_n * sizeof *src->inline_indices);
        copy->ch.inline_indices = copy->inline_indices;
    }
    if (src->i2m.inner_buffer && src->i2m.capacity) {
        copy->i2m_buffer = (u8*)malloc(src->i2m.capacity);
        if (!copy->i2m_buffer) {
            free(copy->inline_indices);
            free(copy);
            return NULL;
        }
        if (src->i2m.write_offset) memcpy(copy->i2m_buffer, src->i2m.inner_buffer, src->i2m.write_offset);
        copy->ch.i2m.inner_buffer = copy->i2m_buffer;
    }
    return copy;
}

GpuChannel* gpu_channel_copy_state(GpuChannelCopy* copy) { return &copy->ch; }

void gpu_channel_copy_commit(GpuChannel* dst, GpuChannelCopy* copy) {
    u32* old_inline = dst->inline_indices;
    u8* old_inner = dst->i2m.inner_buffer;
    *dst = copy->ch;
    dst->inline_indices = copy->inline_indices;
    dst->i2m.inner_buffer = copy->i2m_buffer;
    copy->ch.inline_indices = NULL;
    copy->ch.i2m.inner_buffer = NULL;
    copy->inline_indices = NULL;
    copy->i2m_buffer = NULL;
    free(old_inline);
    free(old_inner);
}

void gpu_channel_copy_free(GpuChannelCopy* copy) {
    if (!copy) return;
    free(copy->inline_indices);
    free(copy->i2m_buffer);
    free(copy);
}
