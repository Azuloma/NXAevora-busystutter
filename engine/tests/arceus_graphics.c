/* SPDX-License-Identifier: GPL-3.0-or-later
   Copyright 2026 the NXAevora contributors */
/* The Anti-aliasing row's TAA options (src/nx/runtime/arceus_graphics.h). */
#include "nx/runtime/arceus_graphics.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void flag(const char* name, const char* value) {
#ifdef _WIN32
    assert(!_putenv_s(name, value));
#else
    assert(!setenv(name, value, 1));
#endif
}
static void unset_flag(const char* name) {
#ifdef _WIN32
    assert(!_putenv_s(name, ""));
#else
    assert(!unsetenv(name));
#endif
}
/* A missing value fails the check, so a wrong NULL return cannot crash the test. */
static int equals(const char* got, const char* want) {
    return got != NULL && !strcmp(got, want);
}

int main(void) {
    const int saved = g_settings.anti_aliasing;
    /* The six switches the row turns on, the one it leaves, and a NULL name */
    assert(equals(arceus_graphics_taa("SNX_ARCEUS_TEMPORAL"), "taa"));
    assert(equals(arceus_graphics_taa("SNX_ARCEUS_TEMPORAL_VECTORS"), "object"));
    assert(equals(arceus_graphics_taa("SNX_ARCEUS_TEMPORAL_REJECT"), "1"));
    assert(equals(arceus_graphics_taa("SNX_ARCEUS_TEMPORAL_CLAMP"), "variance"));
    assert(equals(arceus_graphics_taa("SNX_ARCEUS_TEMPORAL_BLEND"), "adaptive"));
    assert(equals(arceus_graphics_taa("SNX_ARCEUS_TEMPORAL_NEAREST"), "1"));
    assert(arceus_graphics_taa("SNX_ARCEUS_TEMPORAL_HISTORY") == NULL);
    assert(arceus_graphics_taa(NULL) == NULL);

    unset_flag("SNX_ARCEUS_TEMPORAL");
    unset_flag("SNX_ARCEUS_TEMPORAL_VECTORS");
    unset_flag("SNX_ARCEUS_TEMPORAL_REJECT");
    unset_flag("SNX_ARCEUS_TEMPORAL_CLAMP");
    unset_flag("SNX_ARCEUS_TEMPORAL_BLEND");
    unset_flag("SNX_ARCEUS_TEMPORAL_NEAREST");
    g_settings.anti_aliasing = ARCEUS_ANTI_ALIASING_TAA;
    /* TAA is 3: the row gives the six values, and PR1 has no upscaler row */
    assert(equals(arceus_graphics("SNX_ARCEUS_TEMPORAL"), "taa"));
    assert(equals(arceus_graphics("SNX_ARCEUS_TEMPORAL_VECTORS"), "object"));
    assert(equals(arceus_graphics("SNX_ARCEUS_TEMPORAL_REJECT"), "1"));
    assert(equals(arceus_graphics("SNX_ARCEUS_TEMPORAL_CLAMP"), "variance"));
    assert(equals(arceus_graphics("SNX_ARCEUS_TEMPORAL_BLEND"), "adaptive"));
    assert(equals(arceus_graphics("SNX_ARCEUS_TEMPORAL_NEAREST"), "1"));
    assert(arceus_graphics("SNX_ARCEUS_UPSCALER") == NULL);

    /* 0 and 2 have no temporal mode */
    g_settings.anti_aliasing = ARCEUS_ANTI_ALIASING_OFF;
    assert(arceus_graphics("SNX_ARCEUS_TEMPORAL") == NULL);
    assert(arceus_graphics("SNX_ARCEUS_TEMPORAL_VECTORS") == NULL);
    g_settings.anti_aliasing = ARCEUS_ANTI_ALIASING_SMAA;
    assert(arceus_graphics("SNX_ARCEUS_TEMPORAL") == NULL);
    assert(arceus_graphics("SNX_ARCEUS_TEMPORAL_VECTORS") == NULL);

    /* the environment wins, a probe and an off included */
    g_settings.anti_aliasing = ARCEUS_ANTI_ALIASING_TAA;
    flag("SNX_ARCEUS_TEMPORAL_CLAMP", "minmax");
    assert(equals(arceus_graphics("SNX_ARCEUS_TEMPORAL_CLAMP"), "minmax"));
    flag("SNX_ARCEUS_TEMPORAL_NEAREST", "0");
    assert(equals(arceus_graphics("SNX_ARCEUS_TEMPORAL_NEAREST"), "0"));
    flag("SNX_ARCEUS_TEMPORAL", "probe");
    assert(equals(arceus_graphics("SNX_ARCEUS_TEMPORAL"), "probe"));
    flag("SNX_ARCEUS_TEMPORAL", "off");
    assert(equals(arceus_graphics("SNX_ARCEUS_TEMPORAL"), "off"));

    g_settings.anti_aliasing = saved;
    unset_flag("SNX_ARCEUS_TEMPORAL");
    unset_flag("SNX_ARCEUS_TEMPORAL_VECTORS");
    unset_flag("SNX_ARCEUS_TEMPORAL_REJECT");
    unset_flag("SNX_ARCEUS_TEMPORAL_CLAMP");
    unset_flag("SNX_ARCEUS_TEMPORAL_BLEND");
    unset_flag("SNX_ARCEUS_TEMPORAL_NEAREST");
    puts("arceus_graphics: all checks passed");
    return 0;
}
