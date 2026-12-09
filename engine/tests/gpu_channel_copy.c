/* SPDX-License-Identifier: GPL-3.0-or-later
   Copyright 2026 the ScarletNX contributors */
/* The deep copy of a GPU channel's replay state (gpu/channel_copy.c): every field and both heap buffers, the copy's
   buffers are its own, a later write to the source does not reach it, and committing it makes a channel hold its
   state and own its buffers. */
#include "nx/gpu/channel_copy.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;
#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);           \
            failures++;                                                      \
        }                                                                    \
    } while (0)

static void fill(GpuChannel* ch) {
    ch->id = 7;
    for (u32 i = 0; i < GPU_SUBCHANNELS; i++) ch->sub_class[i] = 0xB197u + i;
    ch->pb.mode = 2;
    ch->pb.subchannel = 1;
    ch->pb.method = 0x123;
    ch->pb.method_count = 4;
    for (u32 i = 0; i < PULLER_NUM_REGS; i++) ch->puller[i] = 0x100u + i;
    for (u32 i = 0; i < GPU_ENGINE_METHODS; i++) ch->r3d[i] = 0x2000u + i;
    ch->r3d_dirty = 0x5Au;
    for (u32 i = 0; i < MAXWELL3D_NUM_REGS; i++) ch->r3d_shadow[i] = 0x3000u + i;
    ch->shadow_mode = 3;
    for (u32 i = 0; i < KEPLER_COMPUTE_METHODS; i++) ch->rcomp[i] = 0x4000u + i;
    for (u32 i = 0; i < FERMI2D_METHODS; i++) ch->r2d[i] = 0x5000u + i;
    for (u32 i = 0; i < MAXWELL_DMA_METHODS; i++) ch->rdma[i] = 0x6000u + i;
    for (u32 i = 0; i < KEPLER_I2M_METHODS; i++) ch->ri2m[i] = 0x7000u + i;
    for (u32 i = 0; i < 0x2000; i++) ch->mme_code[i] = 0x8000u + i;
    for (u32 i = 0; i < 0x80; i++) ch->mme_start[i] = 0x9000u + i;
    ch->mme_batch = 9;
    for (u32 i = 0; i < 0x2000; i++) ch->mme_code_batch[i] = i & 1u;
    for (u32 i = 0; i < 0x80; i++) ch->mme_choice[i] = (u8)(i & 3u);
    for (u32 i = 0; i < 0x80; i++) ch->mme_hash[i] = 0xA000u + i;
    ch->mme_upload = 0xB000;
    ch->mme_start_ptr = 0xC000;
    for (u32 i = 0; i < 0x10000; i++) ch->mme_params[i] = 0xD000u + i;
    ch->mme_nparams = 5;
    ch->mme_collecting = 1;
    ch->mme_index = 6;
    ch->mme.regs[0] = 0xE000;
    ch->mme.carry = 1;
    ch->mme.running = 1;
    ch->xfb_reload = 0x3;
    ch->xfb_started = 0x2;
    ch->cb_addr = 0x123456789ABCull;
    ch->cb_n = 3;
    for (u32 i = 0; i < 256; i++) ch->cb_words[i] = 0xF000u + i;
    for (u32 s = 0; s < 5; s++)
        for (u32 i = 0; i < 18; i++) {
            ch->cbind[s][i] = ((u64)s << 40) | i;
            ch->cbind_size[s][i] = s * 18u + i;
        }
    ch->render_off = 1;
    ch->render_pred = 0x11;
    for (u32 i = 0; i < 32; i++) ch->counter_base[i] = 0x11000u + i;
    ch->counter_reset = 0x22;
    ch->instance_count = 3;
    ch->inline_cap = 8;
    ch->inline_n = 3;
    ch->inline_indices = (u32*)malloc((size_t)ch->inline_cap * sizeof *ch->inline_indices);
    for (u32 i = 0; i < ch->inline_cap; i++) ch->inline_indices[i] = 0x12000u + i;
    ch->i2m.regs.dest.address = 0x300000000ull;
    ch->i2m.regs.dest.pitch = 0x40;
    ch->i2m.capacity = 16;
    ch->i2m.copy_size = 12;
    ch->i2m.write_offset = 12;
    ch->i2m.is_linear = 1;
    ch->i2m.inner_buffer = (u8*)malloc(ch->i2m.capacity);
    for (u32 i = 0; i < ch->i2m.capacity; i++) ch->i2m.inner_buffer[i] = (u8)(0x31u + i);
    ch->dma_job_id = 0x14000;
    ch->dma_launch_index = 2;
    ch->park = GPU_PARK_SEMAPHORE;
    ch->park_val = 0x15000;
    ch->park_geq = 1;
    ch->park_addr = 0x16000;
    ch->park_end = 0x17000;
}

static void release(GpuChannel* ch) {
    free(ch->inline_indices);
    free(ch->i2m.inner_buffer);
    free(ch);
}

static void check_equal(const GpuChannel* a, const GpuChannel* b) {
    CHECK(a->id == b->id);
    CHECK(memcmp(a->sub_class, b->sub_class, sizeof a->sub_class) == 0);
    CHECK(memcmp(&a->pb, &b->pb, sizeof a->pb) == 0);
    CHECK(memcmp(a->puller, b->puller, sizeof a->puller) == 0);
    CHECK(memcmp(a->r3d, b->r3d, sizeof a->r3d) == 0);
    CHECK(a->r3d_dirty == b->r3d_dirty);
    CHECK(memcmp(a->r3d_shadow, b->r3d_shadow, sizeof a->r3d_shadow) == 0);
    CHECK(a->shadow_mode == b->shadow_mode);
    CHECK(memcmp(a->rcomp, b->rcomp, sizeof a->rcomp) == 0);
    CHECK(memcmp(a->r2d, b->r2d, sizeof a->r2d) == 0);
    CHECK(memcmp(a->rdma, b->rdma, sizeof a->rdma) == 0);
    CHECK(memcmp(a->ri2m, b->ri2m, sizeof a->ri2m) == 0);
    CHECK(memcmp(a->mme_code, b->mme_code, sizeof a->mme_code) == 0);
    CHECK(memcmp(a->mme_start, b->mme_start, sizeof a->mme_start) == 0);
    CHECK(a->mme_batch == b->mme_batch);
    CHECK(memcmp(a->mme_code_batch, b->mme_code_batch, sizeof a->mme_code_batch) == 0);
    CHECK(memcmp(a->mme_choice, b->mme_choice, sizeof a->mme_choice) == 0);
    CHECK(memcmp(a->mme_hash, b->mme_hash, sizeof a->mme_hash) == 0);
    CHECK(a->mme_upload == b->mme_upload && a->mme_start_ptr == b->mme_start_ptr);
    CHECK(memcmp(a->mme_params, b->mme_params, sizeof a->mme_params) == 0);
    CHECK(a->mme_nparams == b->mme_nparams && a->mme_collecting == b->mme_collecting);
    CHECK(a->mme_index == b->mme_index);
    CHECK(memcmp(&a->mme, &b->mme, sizeof a->mme) == 0);
    CHECK(a->xfb_reload == b->xfb_reload && a->xfb_started == b->xfb_started);
    CHECK(a->cb_addr == b->cb_addr && a->cb_n == b->cb_n);
    CHECK(memcmp(a->cb_words, b->cb_words, sizeof a->cb_words) == 0);
    CHECK(memcmp(a->cbind, b->cbind, sizeof a->cbind) == 0);
    CHECK(memcmp(a->cbind_size, b->cbind_size, sizeof a->cbind_size) == 0);
    CHECK(a->render_off == b->render_off && a->render_pred == b->render_pred);
    CHECK(memcmp(a->counter_base, b->counter_base, sizeof a->counter_base) == 0);
    CHECK(a->counter_reset == b->counter_reset && a->instance_count == b->instance_count);
    CHECK(a->inline_n == b->inline_n && a->inline_cap == b->inline_cap);
    CHECK((a->inline_indices == NULL) == (b->inline_indices == NULL));
    if (a->inline_indices && b->inline_indices)
        CHECK(memcmp(a->inline_indices, b->inline_indices, (size_t)a->inline_n * sizeof *a->inline_indices) == 0);
    CHECK(memcmp(&a->i2m.regs, &b->i2m.regs, sizeof a->i2m.regs) == 0);
    CHECK(a->i2m.capacity == b->i2m.capacity && a->i2m.copy_size == b->i2m.copy_size);
    CHECK(a->i2m.write_offset == b->i2m.write_offset && a->i2m.is_linear == b->i2m.is_linear);
    CHECK((a->i2m.inner_buffer == NULL) == (b->i2m.inner_buffer == NULL));
    if (a->i2m.inner_buffer && b->i2m.inner_buffer)
        CHECK(memcmp(a->i2m.inner_buffer, b->i2m.inner_buffer, a->i2m.write_offset) == 0);
    CHECK(a->dma_job_id == b->dma_job_id && a->dma_launch_index == b->dma_launch_index);
    CHECK(a->park == b->park && a->park_val == b->park_val && a->park_geq == b->park_geq);
    CHECK(a->park_addr == b->park_addr && a->park_end == b->park_end);
}

int main(void) {
    GpuChannel* src = (GpuChannel*)calloc(1, sizeof *src);
    CHECK(src != NULL);
    if (!src) return 1;
    fill(src);

    GpuChannelCopy* copy = gpu_channel_copy_make(src);
    CHECK(copy != NULL);
    if (!copy) return 1;
    GpuChannel* got = gpu_channel_copy_state(copy);
    check_equal(src, got);
    CHECK(got->inline_indices != src->inline_indices);
    CHECK(got->i2m.inner_buffer != src->i2m.inner_buffer);

    src->r3d[0] = 0;
    src->inline_indices[0] = 0;
    src->i2m.inner_buffer[0] = 0;
    CHECK(got->r3d[0] != 0);
    CHECK(got->inline_indices[0] != 0);
    CHECK(got->i2m.inner_buffer[0] == 0x31u);
    CHECK(got->inline_indices[0] == 0x12000u);

    GpuChannel* dst = (GpuChannel*)calloc(1, sizeof *dst);
    CHECK(dst != NULL);
    if (!dst) return 1;
    dst->inline_cap = 2;
    dst->inline_indices = (u32*)malloc(2 * sizeof *dst->inline_indices);
    dst->i2m.capacity = 4;
    dst->i2m.inner_buffer = (u8*)malloc(4);
    u32* const got_inline = got->inline_indices;
    u8* const got_inner = got->i2m.inner_buffer;
    gpu_channel_copy_commit(dst, copy);
    CHECK(dst->inline_indices == got_inline);
    CHECK(dst->i2m.inner_buffer == got_inner);
    CHECK(dst->inline_indices[0] == 0x12000u);
    CHECK(dst->inline_n == 3 && dst->inline_cap == 8);
    CHECK(dst->i2m.write_offset == 12);
    CHECK(dst->r3d[1] == 0x2001u);
    gpu_channel_copy_free(copy);

    GpuChannel* plain = (GpuChannel*)calloc(1, sizeof *plain);
    CHECK(plain != NULL);
    if (!plain) return 1;
    GpuChannelCopy* empty = gpu_channel_copy_make(plain);
    CHECK(empty != NULL);
    if (empty) {
        CHECK(gpu_channel_copy_state(empty)->inline_indices == NULL);
        CHECK(gpu_channel_copy_state(empty)->i2m.inner_buffer == NULL);
        gpu_channel_copy_free(empty);
    }

    release(src);
    free(dst->inline_indices);
    free(dst->i2m.inner_buffer);
    free(dst);
    free(plain);
    if (failures) {
        printf("%d failure(s)\n", failures);
        return 1;
    }
    printf("gpu_channel_copy: ok\n");
    return 0;
}
