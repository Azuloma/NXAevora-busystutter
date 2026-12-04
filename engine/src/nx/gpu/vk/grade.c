/* SPDX-License-Identifier: GPL-3.0-or-later
   Copyright 2026 the NXAevora contributors */
/* The colour grade on the game's own look matrix: at the composite pass's fragment bank 3, a host copy of the bank
   with the matrix and offset corrected by the four Visuals settings. Guest memory is not written and no other
   constant word changes; with all four settings at their neutral values the game's bytes go to the GPU unchanged. */
#include <math.h>
#include <string.h>

#include "nx/gpu/gpu.h"
#include "nx/gpu/vk/grade_math.h"
#include "nx/gpu/vk/vk.h"
#include "nx/runtime/options.h"
#include "nx/runtime/platform/log.h"

/* The reasons a call is refused: each reason says its line once. */
enum {
    GRADE_SAID_POINTERS,
    GRADE_SAID_ADDRESS,
    GRADE_SAID_SMALL,
    GRADE_SAID_SIZE,
    GRADE_SAID_LIMIT,
    GRADE_SAID_STAGE,
    GRADE_SAID_NONFINITE,
    GRADE_SAID_COUNT
};

/* One log line the first time a reason refuses a call, with the values of the call. */
static void grade_refuse(int reason, const char* text, u64 address, u32 bound, u32 size) {
    static int said[GRADE_SAID_COUNT];
    if (said[reason]) return;
    said[reason] = 1;
    LOG("arceus-grade: %s (address %llx, bound %u, size %u): the game's bytes go unchanged\n", text,
        (unsigned long long)address, bound, size);
}

/* 1 when the 9 matrix floats and the 3 offset floats that the correction uses are finite; the unused floats are
   not checked. */
static int grade_look_finite(const float look[GRADE_LOOK_FLOATS]) {
    for (int j = 0; j < 3; ++j)
        for (int i = 0; i < 3; ++i)
            if (!isfinite(look[4 * j + i])) return 0;
    for (int i = 0; i < 3; ++i)
        if (!isfinite(look[GRADE_MATRIX_FLOATS + i])) return 0;
    return 1;
}

/* The look bank 3 of a composite with the four settings applied, as a host copy: 1 when buffer and offset hold it.
   The guest's bytes are read and changed on the host only, and a refused call changes nothing. */
int vk_grade_look_block(u64 address, u32 bound, u32 size, VkBuffer* buffer, u64* offset) {
    if (!buffer || !offset) {
        grade_refuse(GRADE_SAID_POINTERS, "no output for the copy", address, bound, size);
        return 0;
    }
    /* the neutral values come first, so that no refusal line shows while the grade makes no change */
    float saturation, contrast, brightness, temperature;
    __atomic_load((const float*)&g_settings.saturation, &saturation, __ATOMIC_RELAXED);
    __atomic_load((const float*)&g_settings.contrast, &contrast, __ATOMIC_RELAXED);
    __atomic_load((const float*)&g_settings.brightness, &brightness, __ATOMIC_RELAXED);
    __atomic_load((const float*)&g_settings.color_temperature, &temperature, __ATOMIC_RELAXED);
    if (grade_is_neutral(saturation, contrast, brightness, temperature)) return 0;
    if (!address) {
        grade_refuse(GRADE_SAID_ADDRESS, "no address", address, bound, size);
        return 0;
    }
    if (bound < GRADE_LOOK_BYTES) {
        grade_refuse(GRADE_SAID_SMALL, "a bank smaller than the look matrix", address, bound, size);
        return 0;
    }
    if (size > bound) {
        grade_refuse(GRADE_SAID_SIZE, "a read larger than the bank", address, bound, size);
        return 0;
    }
    if (bound > GRADE_BANK_LIMIT) {
        grade_refuse(GRADE_SAID_LIMIT, "a bank larger than the limit", address, bound, size);
        return 0;
    }
    u8 source[GRADE_BANK_LIMIT];
    gmem_read(address, source, bound);
    float look[GRADE_LOOK_FLOATS];
    memcpy(look, source, GRADE_LOOK_BYTES);
    if (!grade_look_finite(look)) {
        grade_refuse(GRADE_SAID_NONFINITE, "a non-finite game matrix", address, bound, size);
        return 0;
    }
    float u[3][3], shift[3];
    grade_correction(saturation, contrast, brightness, temperature, u, shift);
    grade_apply(look, u, shift);
    if (!grade_look_finite(look)) {
        grade_refuse(GRADE_SAID_NONFINITE, "a non-finite corrected matrix", address, bound, size);
        return 0;
    }
    u8* bytes = vk_stage(bound, vk_stage_align(), buffer, offset);
    if (!bytes) {
        grade_refuse(GRADE_SAID_STAGE, "no room for the look copy", address, bound, size);
        return 0;
    }
    memcpy(bytes, source, bound);
    memcpy(bytes, look, GRADE_LOOK_BYTES);
    return 1;
}
