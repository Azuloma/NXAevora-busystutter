/* SPDX-License-Identifier: GPL-3.0-or-later
   Copyright 2026 the NXAevora contributors */
/* The ambient occlusion passes' SPIR-V (shaders/xegtao_prefilter.comp, xegtao_main.comp, xegtao_denoise.comp,
   ao_temporal.comp, ao_apply.frag). The words are in generated files of the same names ending in _spv.c. */
#ifndef SNX_VK_AO_SPV_H
#define SNX_VK_AO_SPV_H
#include "common/cpu/aarch64/cpu.h"

extern const u32 xegtao_prefilter_spv[];
extern const u64 xegtao_prefilter_spv_size;
extern const u32 xegtao_main_spv[];
extern const u64 xegtao_main_spv_size;
extern const u32 xegtao_denoise_spv[];
extern const u64 xegtao_denoise_spv_size;
extern const u32 ao_temporal_spv[];
extern const u64 ao_temporal_spv_size;
extern const u32 ao_apply_spv[];
extern const u64 ao_apply_spv_size;

#endif
