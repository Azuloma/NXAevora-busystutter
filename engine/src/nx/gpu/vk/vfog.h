/* SPDX-License-Identifier: GPL-3.0-or-later
   Copyright 2026 the NXAevora contributors */
/* The volumetric fog: the second unit captures the game's fog constants, removes the game's fog mix from the lit
   draws, fills a host density volume with a compute pass, and draws one debug apply that rebuilds the game fog
   (Replica), writes a flat colour or shows the volume (Density). All images, views, pipelines and descriptor sets are
   the host's; nothing is written to guest memory. With the setting off, nothing is captured, muted or drawn. The
   rules are in vfog_math.h. */
#ifndef SNX_VK_VFOG_H
#define SNX_VK_VFOG_H
#include "nx/gpu/vk/vk.h"

/* The pass's fragment program (shaders/vfog_apply.frag) and compute program (shaders/vfog_inject.comp), in
   generated/spirv/. */
extern const u32 vfog_apply_spv[];
extern const u64 vfog_apply_spv_size;
extern const u32 vfog_inject_spv[];
extern const u64 vfog_inject_spv_size;

/* 1 when the setting runs the pass this frame and no make step failed for the run. */
int vk_vfog_on(void);
/* One draw of the frame, at its setup and before its textures are resolved. It captures the lit draw's inputs and
   records the apply on the first later pass with the same colour target 0 and depth. fs0 is the draw's first fragment
   program (NULL without one), rt its colour targets, n their count and zt its depth target. Called on the draw's
   thread. */
void vk_vfog_before(GpuChannel* ch, const VkSh* fs0, Surf* const* rt, u32 n, Surf* zt);
/* The host copy of fragment bank 3 with the fog alpha moved to 0, for one lit draw. 1 when buffer and offset hold
   the copy; 0 and no change for a NULL output, no address, a read larger than the bank or a bank shorter than the mute
   needs. The guest's bytes are read and changed on the host only. */
int vfog_bank_mute_block(u64 address, u32 bound, u32 size, VkBuffer* buffer, u64* offset);
/* Ends the frame state at the present. */
void vk_vfog_present(void);
/* Drops the pass's objects at a renderer reset. */
void vk_vfog_free(void);

#endif
