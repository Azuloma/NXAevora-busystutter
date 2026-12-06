/* SPDX-License-Identifier: GPL-3.0-or-later
   Copyright 2026 the NXAevora contributors */
#ifndef SNX_VK_UPSCALER_STATE_H
#define SNX_VK_UPSCALER_STATE_H
/* What the last upscaler evaluation did (gpu/vk/temporal.c): its kind, its quality mode, and the extents it took and
   made. The kind and quality values are those of ARCEUS_UPSCALER_* and ARCEUS_UPSCALING_QUALITY_* (runtime/
   arceus_graphics.h), which are those of ImguiFrame's IMGUI_* (gpu/vk/imgui_glue.h). Pure, for a host test. */
#include <stdint.h>
#include <string.h>

enum {
    VK_UPSCALER_STATE_NONE = 0,
    VK_UPSCALER_STATE_DLSS,
    VK_UPSCALER_STATE_FSR,
    VK_UPSCALER_STATE_XESS,
    VK_UPSCALER_STATE_SPATIAL
};
enum {
    VK_UPSCALER_STATE_QUALITY_NATIVE = 0,
    VK_UPSCALER_STATE_QUALITY_QUALITY,
    VK_UPSCALER_STATE_QUALITY_BALANCED,
    VK_UPSCALER_STATE_QUALITY_PERFORMANCE,
    VK_UPSCALER_STATE_QUALITY_ULTRA_PERFORMANCE
};

typedef struct VkUpscalerState {
    int kind;    /* VK_UPSCALER_STATE_*, none when no upscaler ran or the adapter failed */
    int quality; /* VK_UPSCALER_STATE_QUALITY_*, the mode the upscaler was set up with */
    int in_w, in_h;   /* the extent the upscaler took, 0 when none ran */
    int out_w, out_h; /* the extent it made */
} VkUpscalerState;

/* The upscaler an adapter's name (SnxUpscalerApi.name) is, or none. */
static inline int vk_upscaler_state_kind(const char* name) {
    if (name == NULL) return VK_UPSCALER_STATE_NONE;
    if (!strcmp(name, "dlss")) return VK_UPSCALER_STATE_DLSS;
    if (!strcmp(name, "fsr")) return VK_UPSCALER_STATE_FSR;
    if (!strcmp(name, "xess")) return VK_UPSCALER_STATE_XESS;
    if (!strcmp(name, "spatial")) return VK_UPSCALER_STATE_SPATIAL;
    return VK_UPSCALER_STATE_NONE;
}
/* The quality mode the upscaler was set up with: the row's value when its scale is usable at the render resolution,
   Native otherwise (runtime/arceus_graphics.h applies the same fallback to the scene scale). */
static inline int vk_upscaler_state_quality_used(int quality, int usable) {
    return usable ? quality : VK_UPSCALER_STATE_QUALITY_NATIVE;
}
#endif
