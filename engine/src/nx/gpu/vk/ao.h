/* SPDX-License-Identifier: GPL-3.0-or-later
   Copyright 2026 the NXAevora contributors */
/* Ambient occlusion with XeGTAO: the host's passes over the scene depth, and the hook that places them in the game's
   frame. All images, pipelines and descriptor sets are the host's; no byte of guest memory is written. With the
   setting off, nothing is made and no pass is recorded. The rules are in ao_math.h. */
#ifndef SNX_VK_AO_H
#define SNX_VK_AO_H
#include "nx/gpu/vk/vk.h"

/* One colour slot's blend state as the pipeline key reads it, for the lit-order log: the Vulkan enums. */
typedef struct {
    u32 enable, color_src, color_dst, color_op, alpha_src, alpha_dst, alpha_op;
} AoBlend;

/* 1 when the settings run the AO this frame (ambient_occlusion and a strength above 0). */
int vk_ao_on(void);
/* One draw of the frame, at its setup and before its textures are resolved. Records the AO passes when the hook
   fires; fs0 is the draw's first fragment program (NULL without one), rt its colour targets, zt its depth, blends
   the blend state of each colour slot. */
void vk_ao_before(GpuChannel* ch, const VkSh* fs0, Surf* const* rt, u32 n, Surf* zt, const AoBlend* blends);
/* The one-run probe of the lit draw's occlusion input: 1 while the hook holds the frame's lit scene colour, and
   *pass gets the current pass index. Reads only. */
int vk_ao_hook_lit(int* pass);
/* The pass counter for a draw_texture (kind 1) so that the pass indices stay the census's own. */
void vk_ao_note_pass(int kind, Surf* const* rt, u32 n, const Surf* zt);
/* A frame was shown: the hook's state and the pass counter end there. */
void vk_ao_present(void);
/* Drops the AO images and their views. Pipelines and layouts stay for the device lifetime, like other internal ones. */
void vk_ao_free(void);

#endif
