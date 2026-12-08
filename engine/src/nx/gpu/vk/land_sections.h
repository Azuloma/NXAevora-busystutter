/* SPDX-License-Identifier: GPL-3.0-or-later
   Copyright 2026 the NXAevora contributors */
/* The landing loop: the storage results of each finished frame in guest memory, one vk_lock section for each result.
   may_yield and yield are optional: a caller that passes them may let go of the lock between two results. No Vulkan
   type enters, so a host test runs it with fakes. */
#ifndef SNX_GPU_VK_LAND_SECTIONS_H
#define SNX_GPU_VK_LAND_SECTIONS_H
#include "common/cpu/aarch64/cpu.h"

typedef struct LandOps {
    int (*land_one)(void* ctx, u64 frame);   /* 1: one result of frame landed; 0: none of frame is left */
    void (*frame_end)(void* ctx, u64 frame); /* the per-frame end, vk_gfx_image_frame_done */
    int (*may_yield)(void* ctx);             /* NULL, or 1: the outermost vk_lock depth, and a thread waits for it */
    void (*yield)(void* ctx);                /* NULL, or give vk_lock to a waiter, then take it again */
} LandOps;

/* Lands the results of frames *landed + 1 through value, in order. A thread that gets the lock in a gap lands the
   rest of the same frame with this function, and the first caller stops when *landed has reached its frame. */
void land_frames_through(u64* landed, u64 value, const LandOps* ops, void* ctx);

#endif
