/* SPDX-License-Identifier: GPL-3.0-or-later
   Copyright 2026 the NXAevora contributors */
#include "nx/gpu/vk/land_sections.h"

void land_frames_through(u64* landed, u64 value, const LandOps* ops, void* ctx) {
    if (!landed || !ops || !ops->land_one || !ops->frame_end || !ops->may_yield || !ops->yield) return;
    while (*landed < value) {
        const u64 f = *landed + 1;
        while (ops->land_one(ctx, f)) {
            if (ops->may_yield(ctx)) {
                ops->yield(ctx);
                if (*landed >= f) break; /* another thread finished the frame in the gap */
            }
        }
        if (*landed < f) {
            ops->frame_end(ctx, f);
            *landed = f;
        }
    }
}
