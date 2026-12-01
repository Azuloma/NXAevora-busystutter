/* SPDX-License-Identifier: GPL-3.0-or-later
   Copyright 2026 the NXAevora contributors */
/* The rules of the ambient occlusion pass without the renderer: the constants of a frame, the quality table, the AO
   size, the draw that runs the pass, the history reset and the settings' value. Pure C, no Vulkan, no global and no
   allocation; a refused call returns its reason and changes nothing. */
/* Constants and formulas from XeGTAO (Copyright (C) 2016-2021, Intel Corporation, MIT), commit a5b1686c */
#ifndef SNX_VK_AO_MATH_H
#define SNX_VK_AO_MATH_H
#include <math.h>
#include <stdint.h>
#include <string.h>

#include "nx/gpu/vk/temporal_math.h"

/* The XeGTAO defaults of that commit (XE_GTAO_DEFAULT_*), then the frame weight's ends and the depth test's widening. */
#define AO_FINAL_POWER 2.2f
#define AO_FALLOFF_RANGE 0.615f
#define AO_RADIUS_MULTIPLIER 1.457f
#define AO_SAMPLE_DISTRIBUTION_POWER 2.0f
#define AO_THIN_OCCLUDER_COMPENSATION 0.0f
#define AO_DEPTH_MIP_OFFSET 3.30f
#define AO_DENOISE_BLUR_BETA 1.2f
#define AO_NORMAL_BLUR_DEPTH 0.02f /* the 3x3 normal blur's depth tolerance: 2% of the center depth */
#define AO_NOISE_PERIOD 64
#define AO_FRAME_WEIGHT_STILL 0.05f
#define AO_FRAME_WEIGHT 0.1f
#define AO_FRAME_WEIGHT_MOTION_PX 2.0f
#define AO_HISTORY_DEPTH_WIDEN 0.1f
#define AO_HISTORY_DEPTH_EPSILON 0.00001f
#define AO_DEPTH_MIPS 5
/* The XeGTAO noise of the sample's SpatioTemporalNoise: the Hilbert index of a position in the 64 x 64 tile, 288
   index steps a noise index, then the R2 sequence. The main pass stores the term 1.5 smaller for the R8 target. */
#define AO_HILBERT_LEVEL 6
#define AO_HILBERT_WIDTH (1 << AO_HILBERT_LEVEL)
#define AO_NOISE_FRAME_STRIDE 288
#define AO_NOISE_R2_X 0.75487766624669276005f
#define AO_NOISE_R2_Y 0.5698402909980532659114f
#define AO_OCCLUSION_TERM_SCALE 1.5f

/* The Hilbert index of a position in the tile: XeGTAO.h's HilbertIndex (XE_HILBERT_LEVEL 6) in uint. The tile
   repeats, so the position is taken modulo the width. */
static inline uint32_t ao_hilbert_index(uint32_t x, uint32_t y) {
    x &= (uint32_t)(AO_HILBERT_WIDTH - 1);
    y &= (uint32_t)(AO_HILBERT_WIDTH - 1);
    uint32_t index = 0;
    for (uint32_t level = (uint32_t)(AO_HILBERT_WIDTH / 2); level > 0; level /= 2) {
        const uint32_t region_x = (x & level) > 0 ? 1u : 0u;
        const uint32_t region_y = (y & level) > 0 ? 1u : 0u;
        index += level * level * ((3u * region_x) ^ region_y);
        if (region_y == 0) {
            if (region_x == 1u) {
                x = (uint32_t)(AO_HILBERT_WIDTH - 1) - x;
                y = (uint32_t)(AO_HILBERT_WIDTH - 1) - y;
            }
            const uint32_t temp = x;
            x = y;
            y = temp;
        }
    }
    return index;
}

/* The noise pair of a pixel: the Hilbert index of its tile position plus AO_NOISE_FRAME_STRIDE a noise index, then
   the R2 sequence of that one scalar. Both values are in [0, 1). A NULL out is skipped. */
static inline void ao_noise(uint32_t x, uint32_t y, int32_t noise_index, float out[2]) {
    if (out == NULL) return;
    const uint32_t index =
        ao_hilbert_index(x, y) + (uint32_t)AO_NOISE_FRAME_STRIDE * (uint32_t)noise_index;
    const float value_x = 0.5f + (float)index * AO_NOISE_R2_X;
    const float value_y = 0.5f + (float)index * AO_NOISE_R2_Y;
    out[0] = value_x - floorf(value_x);
    out[1] = value_y - floorf(value_y);
}

/* The frame's share of the blend: AO_FRAME_WEIGHT_STILL standing, AO_FRAME_WEIGHT from AO_FRAME_WEIGHT_MOTION_PX of
   motion a frame on and more. A negative or NaN motion is standing. */
static inline float ao_frame_weight(float motion_px) {
    if (!(motion_px > 0.0f)) return AO_FRAME_WEIGHT_STILL;
    const float t = motion_px / AO_FRAME_WEIGHT_MOTION_PX;
    if (t >= 1.0f) return AO_FRAME_WEIGHT;
    return AO_FRAME_WEIGHT_STILL + (AO_FRAME_WEIGHT - AO_FRAME_WEIGHT_STILL) * t;
}

/* The game lit draw's fog factor: two linear saturating ramps (distance and height), their sum clamped to 1, times the
   fog alpha. Each ramp's normaliser is the game's max(range, floor). A zero normaliser (no range and no floor) leaves
   its ramp at 0. */
static inline float ao_fog_k(float dist, float height, float e64x, float e64y, float e64z, float e64w,
                             float floor_value, float alpha) {
    const float span_d = e64y - e64x;
    const float span_h = e64w - e64z;
    const float denom_d = span_d > floor_value ? span_d : floor_value;
    const float denom_h = span_h > floor_value ? span_h : floor_value;
    const float d = denom_d > 0.0f ? (dist - e64x) / denom_d : 0.0f;
    const float h = denom_h > 0.0f ? (height - e64z) / denom_h : 0.0f;
    const float ramp_d = d < 0.0f ? 0.0f : (d > 1.0f ? 1.0f : d);
    const float ramp_h = h < 0.0f ? 0.0f : (h > 1.0f ? 1.0f : h);
    const float sum = ramp_d + ramp_h;
    return (sum < 1.0f ? sum : 1.0f) * alpha;
}

/* The 0x2C G-buffer texel's octahedral normal (lit1:1016-1321). 15.9375 = 255/16 splits G into the two nibbles, the
   low nibble and B complete y; 4080 = 255*16 and 4096 = 16*256 are the two 12-bit ranges. scale is bank 1 element 0
   component 0. The game keeps the z of 1-|x|-|y| (negative after the fold) and normalizes; 0 on a bad input. */
static inline int ao_normal_decode(float r, float g, float b, float scale, float out[3]) {
    if (out == NULL) return 0;
    if (!isfinite(r) || !isfinite(g) || !isfinite(b) || !isfinite(scale) || scale == 0.0f) return 0;
    const float g16 = g * 15.9375f;
    const float ghi = floorf(g16);
    const float xraw = r * 4080.0f + ghi;
    const float yraw = (g16 - ghi) * 4096.0f + b * 255.0f;
    float x = xraw * scale - 1.0f;
    float y = yraw * scale - 1.0f;
    x = x < -1.0f ? -1.0f : (x > 1.0f ? 1.0f : x);
    y = y < -1.0f ? -1.0f : (y > 1.0f ? 1.0f : y);
    const float z = 1.0f - fabsf(x) - fabsf(y);
    if (z < 0.0f) {
        const float sx = x < 0.0f ? -1.0f : 1.0f;
        const float sy = y < 0.0f ? -1.0f : 1.0f;
        const float ax = fabsf(x), ay = fabsf(y);
        x = sx * (1.0f - ay);
        y = sy * (1.0f - ax);
    }
    const float len = sqrtf(x * x + y * y + z * z);
    if (!(len > 0.0f)) return 0;
    out[0] = x / len;
    out[1] = y / len;
    out[2] = z / len;
    return 1;
}

/* The inverse of a row-major 3x3, out[3r+c]. 0 when the determinant is near zero. */
static inline int ao_mat3_inverse(const float m[9], float out[9]) {
    if (m == NULL || out == NULL) return 0;
    const float a = m[0], b = m[1], c = m[2], d = m[3], e = m[4], f = m[5], g = m[6], h = m[7], i = m[8];
    const float det = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g);
    if (!(fabsf(det) > 1e-12f)) return 0;
    const float inv = 1.0f / det;
    out[0] = (e * i - f * h) * inv; out[1] = (c * h - b * i) * inv; out[2] = (b * f - c * e) * inv;
    out[3] = (f * g - d * i) * inv; out[4] = (a * i - c * g) * inv; out[5] = (c * d - a * f) * inv;
    out[6] = (d * h - e * g) * inv; out[7] = (b * g - a * h) * inv; out[8] = (a * e - b * d) * inv;
    return 1;
}

/* The world-to-view 3x3 for the AO: the game's row-vector view-projection vp[16] and projection p[16] (bank 4 +0x00
   and +0x80) give V = VP * inverse(P). out is V row-major, which a GLSL column-major mat3 reads as V transposed, so
   the shader's out * n_world is n_world * V. 0 when P has no inverse. */
static inline int ao_normal_view_matrix(const float vp[16], const float p[16], float out[9]) {
    if (vp == NULL || p == NULL || out == NULL) return 0;
    const float vpm[9] = {vp[0], vp[1], vp[2], vp[4], vp[5], vp[6], vp[8], vp[9], vp[10]};
    const float pm[9] = {p[0], p[1], p[2], p[4], p[5], p[6], p[8], p[9], p[10]};
    float pinv[9];
    if (!ao_mat3_inverse(pm, pinv)) return 0;
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++)
            out[3 * r + c] =
                vpm[3 * r + 0] * pinv[0 + c] + vpm[3 * r + 1] * pinv[3 + c] + vpm[3 * r + 2] * pinv[6 + c];
    return 1;
}

/* The view normal in XeGTAO's frame: the column-major 3x3 out of ao_normal_view_matrix times a world normal, with its
   z negated because the game's view z is negative in front and XeGTAO works with +z = the view depth. */
static inline void ao_normal_view(const float m[9], const float n[3], float out[3]) {
    if (m == NULL || n == NULL || out == NULL) return;
    for (int r = 0; r < 3; r++) out[r] = m[0 + r] * n[0] + m[3 + r] * n[1] + m[6 + r] * n[2];
    out[2] = -out[2];
}

/* The depth-guided weight of one 3x3 normal tap: 1 at the same depth, 0 beyond 2% of the center depth. */
static inline float ao_normal_blur_weight(float z_center, float z_neighbor) {
    if (!(z_center > 0.0f)) return 0.0f;
    const float w = 1.0f - fabsf(z_center - z_neighbor) / (AO_NORMAL_BLUR_DEPTH * z_center);
    return w < 0.0f ? 0.0f : (w > 1.0f ? 1.0f : w);
}

/* The history kept between the frame's 3x3 least and greatest AO (temporal_resolve.frag's neighbourhood clamp). */
static inline float ao_history_clamp(float history, float low, float high) {
    if (history < low) return low;
    if (history > high) return high;
    return history;
}

/* 1 when the expected old view depth lies in the history's 3x3 range, the range AO_HISTORY_DEPTH_WIDEN wider, as
   temporal_resolve.frag:146 tests it. 0 rejects the history. */
static inline int ao_depth_accepts(float expected, float nearest, float farthest) {
    const float low = nearest * (1.0f - AO_HISTORY_DEPTH_WIDEN) - AO_HISTORY_DEPTH_EPSILON;
    const float high = farthest * (1.0f + AO_HISTORY_DEPTH_WIDEN) + AO_HISTORY_DEPTH_EPSILON;
    return expected >= low && expected <= high;
}

/* The probe's reprojection in image space: from image NDC u of a scene pixel (scene_w, scene_h) to the scene
   viewport's clip NDC (V), through the probe's reprojection, then back through V. V is affine in x and y, and z and w
   stay. The frame before's viewport is taken as this frame's. The jitter goes as a direction. 0 on success, else
   AO_IMAGE_REPROJECT_INPUT. */
enum { AO_IMAGE_REPROJECT_OK = 0, AO_IMAGE_REPROJECT_INPUT = 101 };
static inline int ao_image_reproject(const float reproject[16], const float jitter[2], const float viewport[4],
                                     int scene_w, int scene_h, float image_reproject[16], float image_jitter[2]) {
    if (reproject == NULL || jitter == NULL || viewport == NULL || image_reproject == NULL || image_jitter == NULL)
        return AO_IMAGE_REPROJECT_INPUT;
    if (scene_w < 1 || scene_h < 1) return AO_IMAGE_REPROJECT_INPUT;
    if (!isfinite(viewport[0]) || !isfinite(viewport[1]) || !isfinite(viewport[2]) || !isfinite(viewport[3]))
        return AO_IMAGE_REPROJECT_INPUT;
    if (!(viewport[2] != 0.0f) || !(viewport[3] != 0.0f)) return AO_IMAGE_REPROJECT_INPUT;
    const double a = (double)scene_w / (double)viewport[2];
    const double s = (double)scene_h / (double)viewport[3];
    const double tx = a - 2.0 * (double)viewport[0] / (double)viewport[2] - 1.0;
    const double ty = s - 2.0 * (double)viewport[1] / (double)viewport[3] - 1.0;
    /* row vectors: p x V, then x reproject, then x the inverse of V */
    const double v[16] = {a, 0.0, 0.0, 0.0, 0.0, s, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, tx, ty, 0.0, 1.0};
    const double vi[16] = {1.0 / a, 0.0, 0.0, 0.0, 0.0, 1.0 / s, 0.0, 0.0,
                           0.0, 0.0, 1.0, 0.0, -tx / a, -ty / s, 0.0, 1.0};
    double r[16], temp[16], m[16];
    for (int i = 0; i < 16; i++) r[i] = (double)reproject[i];
    temporal_multiply_d(v, r, temp);
    temporal_multiply_d(temp, vi, m);
    for (int i = 0; i < 16; i++) image_reproject[i] = (float)m[i];
    image_jitter[0] = jitter[0] / (float)a;
    image_jitter[1] = jitter[1] / (float)s;
    return AO_IMAGE_REPROJECT_OK;
}

/* The value of the ambient_occlusion setting that runs the pass. */
enum { AO_MODE_OFF = 0, AO_MODE_XEGTAO = 1 };

/* The value of the ao_debug_view setting that shows the AO value as a grey mask. */
enum { AO_DEBUG_VIEW_OFF = 0, AO_DEBUG_VIEW_MASK = 1 };

/* 1 when the ao_debug_view setting asks for the grey mask, else 0. */
static inline int ao_debug_mask(int value) { return value == AO_DEBUG_VIEW_MASK; }

/* XeGTAO's GTAOConstants in its order and its types: 7 pairs and 10 singles, 24 32-bit words (96 bytes). */
typedef struct {
    int32_t ViewportSize[2];
    float ViewportPixelSize[2];
    float DepthUnpackConsts[2];
    float CameraTanHalfFOV[2];
    float NDCToViewMul[2];
    float NDCToViewAdd[2];
    float NDCToViewMul_x_PixelSize[2];
    float EffectRadius;
    float EffectFalloffRange;
    float RadiusMultiplier;
    float Padding0;
    float FinalValuePower;
    float DenoiseBlurBeta;
    float SampleDistributionPower;
    float ThinOccluderCompensation;
    float DepthMIPSamplingOffset;
    int32_t NoiseIndex;
} AoConstants;
_Static_assert(sizeof(AoConstants) == 96, "the XeGTAO constants are 24 words");

/* ao_constants' own refusal, away from the TEMPORAL_PROJECTION_* codes (0 to 8). */
enum { AO_CONSTANTS_INPUT = 100 };

/* Fills the XeGTAO constants of a frame from the game's projection, the depth translate and scale of the viewport,
   the AO size, the radius, the strength and the frame index. 0 on success, else the temporal projection's code or
   AO_CONSTANTS_INPUT; a refusal leaves out all zero. The projection is the block without the TAA jitter. */
static inline int ao_constants(const float proj[16], float depth_translate, float depth_scale, int ao_w, int ao_h,
                               float radius, float strength, uint32_t frame, AoConstants* out) {
    if (out == NULL) return AO_CONSTANTS_INPUT;
    *out = (AoConstants){0};
    if (proj == NULL) return AO_CONSTANTS_INPUT;
    if (ao_w < 1 || ao_h < 1) return AO_CONSTANTS_INPUT;
    if (!isfinite(depth_translate) || !isfinite(depth_scale) || depth_scale == 0.0f) return AO_CONSTANTS_INPUT;
    TemporalProjection camera;
    const int code = temporal_projection_camera(proj, &camera);
    if (code != TEMPORAL_PROJECTION_OK) return code;
    const float tan_x = 1.0f / proj[0];
    const float tan_y = 1.0f / proj[5];
    const float pixel_x = 1.0f / (float)ao_w;
    const float pixel_y = 1.0f / (float)ao_h;
    /* XeGTAO decodes the view depth d = Mul / (Add - raw) with d = -z (XeGTAO.hlsli:112-118). The game stores
       s = (A z + B) / (-z) and raw = translate + scale * s, so Mul = -B * scale and Add = translate - A * scale. */
    out->ViewportSize[0] = ao_w;
    out->ViewportSize[1] = ao_h;
    out->ViewportPixelSize[0] = pixel_x;
    out->ViewportPixelSize[1] = pixel_y;
    out->DepthUnpackConsts[0] = -proj[14] * depth_scale;
    out->DepthUnpackConsts[1] = depth_translate - proj[10] * depth_scale;
    out->CameraTanHalfFOV[0] = tan_x;
    out->CameraTanHalfFOV[1] = tan_y;
    out->NDCToViewMul[0] = tan_x * 2.0f;
    out->NDCToViewMul[1] = tan_y * -2.0f;
    out->NDCToViewAdd[0] = tan_x * -1.0f;
    out->NDCToViewAdd[1] = tan_y * 1.0f;
    out->NDCToViewMul_x_PixelSize[0] = out->NDCToViewMul[0] * pixel_x;
    out->NDCToViewMul_x_PixelSize[1] = out->NDCToViewMul[1] * pixel_y;
    out->EffectRadius = radius;
    out->EffectFalloffRange = AO_FALLOFF_RANGE;
    out->RadiusMultiplier = AO_RADIUS_MULTIPLIER;
    out->Padding0 = 0.0f;
    out->FinalValuePower = AO_FINAL_POWER * strength;
    out->DenoiseBlurBeta = AO_DENOISE_BLUR_BETA;
    out->SampleDistributionPower = AO_SAMPLE_DISTRIBUTION_POWER;
    out->ThinOccluderCompensation = AO_THIN_OCCLUDER_COMPENSATION;
    out->DepthMIPSamplingOffset = AO_DEPTH_MIP_OFFSET;
    out->NoiseIndex = (int32_t)(frame % (uint32_t)AO_NOISE_PERIOD);
    return TEMPORAL_PROJECTION_OK;
}

/* The rays of one AO pixel: a count of slices and a count of steps in each slice. */
typedef struct {
    int slices;
    int steps;
} AoQuality;

/* The XeGTAO quality presets, Low to Ultra. A level outside them has no rays. */
static inline AoQuality ao_quality(int level) {
    static const AoQuality table[4] = {{1, 2}, {2, 2}, {3, 3}, {9, 3}};
    if (level < 0 || level > 3) return (AoQuality){0, 0};
    return table[level];
}

/* The AO size: full is the scene size, half is ceil(size / 2). A size below 1 gives 0 x 0; a NULL out is skipped. */
static inline void ao_size(int w, int h, int half, int* aw, int* ah) {
    int width = 0;
    int height = 0;
    if (w >= 1 && h >= 1) {
        width = half ? (w + 1) / 2 : w;
        height = half ? (h + 1) / 2 : h;
    }
    if (aw != NULL) *aw = width;
    if (ah != NULL) *ah = height;
}

/* The scene pixel of an AO pixel p: origin + p * (half ? 2 : 1). */
static inline int ao_scene_pixel(int p, int origin, int half) { return origin + p * (half ? 2 : 1); }

/* The AO pixel of a scene pixel q: (q - origin) / (half ? 2 : 1). */
static inline int ao_ao_pixel(int q, int origin, int half) { return (q - origin) / (half ? 2 : 1); }

/* 1 when the AO runs: the mode is XeGTAO and the strength is above 0 and finite. Strength 0 runs no pass, because
   the apply step's pow(0, 0) is undefined in GLSL. */
static inline int ao_active(int mode, float strength) {
    return mode == AO_MODE_XEGTAO && isfinite(strength) && strength > 0.0f;
}

/* One draw of the frame as the hook reads it: colour target 0 (address, size, channels), the depth target (address,
   size), whether it writes depth, its render pass index, and whether it is the G-buffer draw (where camera_take
   runs). The depth size is 0 x 0 when the draw has no depth target. */
typedef struct {
    uint64_t color0;
    int w, h, components;
    uint64_t depth;
    int depth_w, depth_h;
    int depth_write;
    int pass;
    int gbuffer;
} AoDraw;

/* The hook's state in one frame: the G-buffer depth, its size and its pass, the lit scene colour and its pass, and
   the fired flag. ao_hook_reset at each present. */
typedef struct {
    uint64_t depth;
    int depth_w, depth_h, gbuffer_pass;
    uint64_t lit;
    int lit_pass;
    int fired;
} AoHook;

/* The pass index of a frame that has no G-buffer draw yet. */
#define AO_NO_PASS (-1)

/* Drops the state of the frame: the next frame finds its own G-buffer draw and lit colour. */
static inline void ao_hook_reset(AoHook* hook) {
    if (hook == NULL) return;
    *hook = (AoHook){0, 0, 0, AO_NO_PASS, 0, 0, 0};
}

/* 1 at the draw where the AO runs: the first draw of a later pass than the lit draw that writes the lit scene colour
   with the G-buffer depth, whether it writes depth or not. Each other draw returns 0 and changes nothing. The
   G-buffer draw keeps the size of its depth target, because it has no target in colour slot 0. */
static inline int ao_hook_step(AoHook* hook, const AoDraw* draw) {
    if (hook == NULL || draw == NULL || hook->fired) return 0;
    if (draw->gbuffer) {
        hook->depth = draw->depth;
        hook->depth_w = draw->depth_w;
        hook->depth_h = draw->depth_h;
        hook->gbuffer_pass = draw->pass;
        hook->lit = 0;
        hook->lit_pass = 0;
        return 0;
    }
    if (hook->gbuffer_pass == AO_NO_PASS) return 0;
    if (hook->lit == 0) {
        if (draw->pass > hook->gbuffer_pass && draw->color0 != 0 && draw->depth == hook->depth &&
            draw->w == hook->depth_w && draw->h == hook->depth_h && draw->components >= 3) {
            hook->lit = draw->color0;
            hook->lit_pass = draw->pass;
        }
        return 0;
    }
    if (draw->pass > hook->lit_pass && draw->color0 == hook->lit && draw->depth == hook->depth) {
        hook->fired = 1;
        return 1;
    }
    return 0;
}

/* The frame's numbers that end the AO history: the size, the mode and the resolution of the AO image. */
typedef struct {
    int w, h, mode, resolution, valid;
} AoHistoryKey;

/* 1 when the history must be dropped: the first frame, a camera cut, or a change of the size, the mode or the
   resolution. 0 keeps it. */
static inline int ao_history_reset(const AoHistoryKey* last, const AoHistoryKey* now, int camera_cut) {
    if (now == NULL) return 1;
    if (last == NULL || !last->valid) return 1;
    if (camera_cut) return 1;
    return last->w != now->w || last->h != now->h || last->mode != now->mode || last->resolution != now->resolution;
}

/* The size of one prefilter MIP level of a width or height: the level above halved, rounded down, at least 1. 0 for
   a size below 1 or a level outside 0 to AO_DEPTH_MIPS - 1. */
static inline int ao_mip_size(int size, int level) {
    if (size < 1 || level < 0 || level >= AO_DEPTH_MIPS) return 0;
    const int value = size >> level;
    return value > 0 ? value : 1;
}

/* The workgroups of a compute pass over size texels: the count rounded up to the group, 0 when size or group is
   below 1. */
static inline int ao_groups(int size, int group) {
    if (size < 1 || group < 1) return 0;
    return (size + group - 1) / group;
}

/* The colour targets a pass key holds: the renderer's eight slots. */
#define AO_PASS_TARGETS 8

/* What makes a new pass in the frame, as the pass census reads it: the draw kind, the count of colour targets, the
   depth target and each colour target's address. */
typedef struct {
    int valid;
    int kind;
    int n;
    int has_depth;
    uint64_t depth;
    uint64_t color[AO_PASS_TARGETS];
} AoPassKey;

/* 1 when the draw begins a new pass: a change from the last pass, or no last pass. 0 keeps the pass. */
static inline int ao_pass_changed(const AoPassKey* last, const AoPassKey* now) {
    if (now == NULL) return 1;
    if (last == NULL || !last->valid) return 1;
    if (last->kind != now->kind || last->n != now->n || last->has_depth != now->has_depth) return 1;
    if (now->has_depth && last->depth != now->depth) return 1;
    for (int i = 0; i < now->n && i < AO_PASS_TARGETS; i++)
        if (last->color[i] != now->color[i]) return 1;
    return 0;
}

#endif
