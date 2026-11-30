/* SPDX-License-Identifier: GPL-3.0-or-later
   Copyright 2026 the NXAevora contributors */
#ifndef SNX_ARCEUS_GRAPHICS_H
#define SNX_ARCEUS_GRAPHICS_H
#include <stdlib.h>
#include <string.h>
#include "snx_settings.h" /* g_settings.anti_aliasing */
enum {
    ARCEUS_ANTI_ALIASING_OFF,
    ARCEUS_ANTI_ALIASING_FXAA,
    ARCEUS_ANTI_ALIASING_SMAA,
    ARCEUS_ANTI_ALIASING_TAA
};
/* The TAA options the Anti-aliasing row turns on, by switch name; NULL for a switch it does not set. */
static inline const char* arceus_graphics_taa(const char* name) {
    if (!name) return NULL;
    if (!strcmp(name, "SNX_ARCEUS_TEMPORAL")) return "taa";
    if (!strcmp(name, "SNX_ARCEUS_TEMPORAL_VECTORS")) return "object";
    if (!strcmp(name, "SNX_ARCEUS_TEMPORAL_REJECT")) return "1";
    if (!strcmp(name, "SNX_ARCEUS_TEMPORAL_CLAMP")) return "variance";
    if (!strcmp(name, "SNX_ARCEUS_TEMPORAL_BLEND")) return "adaptive";
    if (!strcmp(name, "SNX_ARCEUS_TEMPORAL_NEAREST")) return "1";
    return NULL;
}
/* A graphics switch's value: the environment's when set, else the row's own, else none. */
static inline const char* arceus_graphics(const char* name) {
    if (!name) return NULL;
    const char* value = getenv(name);
    if (value) return value;
    if (g_settings.anti_aliasing != ARCEUS_ANTI_ALIASING_TAA) return NULL;
    return arceus_graphics_taa(name);
}
#endif
