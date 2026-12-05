/* SPDX-License-Identifier: GPL-3.0-or-later
   Copyright 2026 the NXAevora contributors */
/* The rules of the volumetric fog pass without the renderer: the lit draw's program hashes, the fragment bank sizes
   and their captured words, the mute of the game's fog alpha, the fog factor and the replica colour. Pure C, no Vulkan
   call, no global and no allocation; a refused call returns 0 and changes nothing. */
#ifndef SNX_VK_VFOG_MATH_H
#define SNX_VK_VFOG_MATH_H
#include <math.h>
#include <stdint.h>
#include <string.h>

/* The fragment programs of the game's lit draws, from the caller's decision. */
#define VFOG_LIT_HASH_A UINT64_C(0x89619027ba43e5d3)
#define VFOG_LIT_HASH_B UINT64_C(0xfddd1ce88da11da0)
#define VFOG_LIT_HASH_C UINT64_C(0xe02c1a109a77fac4)
#define VFOG_LIT_HASH_D UINT64_C(0xf4d83b716644640f)

/* The fragment bank sizes the capture needs: bank 3 keeps C, e64, e121 and the sun at +2396, bank 4 the world matrix
   and e19 at +304, and bank 1 the floor at +32. */
#define VFOG_BANK3_CAPTURE_MIN 2400u
#define VFOG_BANK4_CAPTURE_MIN 320u
#define VFOG_BANK1_CAPTURE_MIN 36u
/* The fragment bank 3 size the mute needs: C.a ends at byte 1023. */
#define VFOG_BANK3_MUTE_MIN 1040u

/* The captured words of the lit draw's fragment banks 3, 4 and 1. */
#define VFOG_C_OFFSET 1008u        /* bank 3 element 63: rgb fog colour, a fog alpha */
#define VFOG_C_ALPHA_OFFSET 1020u  /* the a part of C */
#define VFOG_E64_OFFSET 1024u      /* bank 3 element 64: x, y distance ramp; z, w height ramp */
#define VFOG_E121_OFFSET 1936u     /* bank 3 element 121: probe only */
#define VFOG_SUN_DIR_OFFSET 1168u  /* bank 3 element 73: the sun direction, 3 floats */
#define VFOG_SUN_COLOUR_OFFSET 2384u
#define VFOG_SUN_INTENSITY_OFFSET 2396u
#define VFOG_E19_OFFSET 304u       /* bank 4 element 19: xyz reference point */
#define VFOG_M_OFFSET 192u         /* bank 4 elements 12-15: the four columns of M */
#define VFOG_FLOOR_OFFSET 32u      /* bank 1 element 2.x: the small floor of both normalisers */

/* The probe line: a value change above this absolute delta, and the least frames between two lines. */
#define VFOG_LOG_DELTA 1e-3f
#define VFOG_LOG_FRAMES 60u

/* The debug view values. */
#define VFOG_DEBUG_OFF 0
#define VFOG_DEBUG_REPLICA 1
#define VFOG_DEBUG_FLAT 2
#define VFOG_DEBUG_DENSITY 3

/* The density volume: a fixed 160 x 90 grid of columns and 64 slices. */
#define VFOG_GRID_X 160
#define VFOG_GRID_Y 90
#define VFOG_SLICES 64
/* The slice distances: near is fixed, far is the game's fog end clamped to this range. */
#define VFOG_NEAR 0.5f
#define VFOG_FAR_MIN 50.0f
#define VFOG_FAR_MAX 5000.0f
/* The froxel direction's depth in the inverse projection: the stored depth is reversed, so use 0.5. */
#define VFOG_DIR_DEPTH 0.5f
/* The density's start values from the caller's decision; unit 3 tunes the extinction. */
#define VFOG_EXTINCTION_SCALE 2.0f
#define VFOG_NOISE_AMOUNT 0.3f
#define VFOG_NOISE_SCALE 0.05f
/* The density debug view: the grey's distance. */
#define VFOG_DEBUG_SIGMA_DISTANCE 100.0f

/* 1 when the hash is a lit program of the game. */
static inline int vfog_lit_program(uint64_t hash) {
    return hash == VFOG_LIT_HASH_A || hash == VFOG_LIT_HASH_B || hash == VFOG_LIT_HASH_C ||
           hash == VFOG_LIT_HASH_D;
}

/* 1 when bank 3 holds C, e64, e121 and the sun. */
static inline int vfog_bank3_capture_ok(uint32_t size) { return size >= VFOG_BANK3_CAPTURE_MIN; }

/* 1 when bank 4 holds M and e19. */
static inline int vfog_bank4_capture_ok(uint32_t size) { return size >= VFOG_BANK4_CAPTURE_MIN; }

/* 1 when bank 1 holds the floor. */
static inline int vfog_bank1_capture_ok(uint32_t size) { return size >= VFOG_BANK1_CAPTURE_MIN; }

/* 1 when bank 3 holds C, so that its alpha can be muted. */
static inline int vfog_bank3_mute_ok(uint32_t size) { return size >= VFOG_BANK3_MUTE_MIN; }

/* Sets the four alpha bytes of C to 0 in a host copy of fragment bank 3. 1 when written; 0 and no change for a NULL
   buffer or a buffer shorter than the mute needs. */
static inline int vfog_mute_alpha(uint8_t* bytes, uint32_t size) {
    if (bytes == NULL || !vfog_bank3_mute_ok(size)) return 0;
    memset(bytes + VFOG_C_ALPHA_OFFSET, 0, 4);
    return 1;
}

/* The game lit draw's fog factor: two linear saturating ramps (distance and height), their sum clamped to 1, times the
   fog alpha. Each ramp's normaliser is the game's max(range, floor). A zero normaliser (no range and no floor) leaves
   its ramp at 0. The height is the absolute world height difference, so the caller passes |world.y - e19.y|. */
static inline float vfog_fog_k(float dist, float height, float e64x, float e64y, float e64z, float e64w,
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

/* The debug view: the value 0 to 3, else 0. */
static inline int vfog_debug_mode(int value) { return value >= 0 && value <= VFOG_DEBUG_DENSITY ? value : 0; }

/* The game's fog end clamped to the froxel far range. */
static inline float vfog_far(float e64y) {
    return e64y < VFOG_FAR_MIN ? VFOG_FAR_MIN : (e64y > VFOG_FAR_MAX ? VFOG_FAR_MAX : e64y);
}

/* The distance of a continuous slice s in [0, n]: near * (far / near)^(s / n). s = 0 gives near and s = n gives far.
   A near of 0 or less, a far not past near, or an n of 0 or less is refused with 0. */
static inline float vfog_slice_depth(float s, float near_dist, float far_dist, float n) {
    if (!(near_dist > 0.0f) || !(far_dist > near_dist) || !(n > 0.0f)) return 0.0f;
    if (!(s > 0.0f)) return near_dist;
    if (s >= n) return far_dist;
    return near_dist * powf(far_dist / near_dist, s / n);
}

/* The continuous slice of a distance d: n * ln(d / near) / ln(far / near), clamped to [0, n]. A zero or negative d,
   a near of 0 or less, a far not past near or an n of 0 or less is refused with 0. */
static inline float vfog_slice_index(float d, float near_dist, float far_dist, float n) {
    if (!(near_dist > 0.0f) || !(far_dist > near_dist) || !(n > 0.0f) || !(d > 0.0f)) return 0.0f;
    const float index = n * logf(d / near_dist) / logf(far_dist / near_dist);
    return index < 0.0f ? 0.0f : (index > n ? n : index);
}

/* The game's distance ramp: saturate((dist - e64x) / max(e64y - e64x, floor)). A zero normaliser gives 0. */
static inline float vfog_ramp(float dist, float e64x, float e64y, float floor_value) {
    const float span = e64y - e64x;
    const float denom = span > floor_value ? span : floor_value;
    if (!(denom > 0.0f)) return 0.0f;
    const float d = (dist - e64x) / denom;
    return d < 0.0f ? 0.0f : (d > 1.0f ? 1.0f : d);
}

/* The height falloff: exp(-falloff * max(0, py - e19y)); 1 at and below the camera height. */
static inline float vfog_height(float py, float e19y, float falloff) {
    const float h = py - e19y;
    return expf(-falloff * (h > 0.0f ? h : 0.0f));
}

/* One 32-bit hash of a lattice point. */
static inline uint32_t vfog_noise_hash(int32_t x, int32_t y, int32_t z) {
    uint32_t h = (uint32_t)x * 374761393u + (uint32_t)y * 668265263u + (uint32_t)z * 2147483647u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return h ^ (h >> 16);
}

/* A lattice point's value in [0, 1]. */
static inline float vfog_noise_unit(int32_t x, int32_t y, int32_t z) {
    return (float)(vfog_noise_hash(x, y, z) >> 8) * (1.0f / 16777216.0f);
}

/* A static 3D value noise at a world point: a trilinear blend of the eight lattice values, each in [0, 1], so the
   result is in [0, 1] too. The same point gives the same value in every run. */
static inline float vfog_noise3(float x, float y, float z) {
    const float fx = floorf(x), fy = floorf(y), fz = floorf(z);
    const int32_t ix = (int32_t)fx, iy = (int32_t)fy, iz = (int32_t)fz;
    float tx = x - fx, ty = y - fy, tz = z - fz;
    tx = tx * tx * (3.0f - 2.0f * tx);
    ty = ty * ty * (3.0f - 2.0f * ty);
    tz = tz * tz * (3.0f - 2.0f * tz);
    const float c000 = vfog_noise_unit(ix, iy, iz), c100 = vfog_noise_unit(ix + 1, iy, iz);
    const float c010 = vfog_noise_unit(ix, iy + 1, iz), c110 = vfog_noise_unit(ix + 1, iy + 1, iz);
    const float c001 = vfog_noise_unit(ix, iy, iz + 1), c101 = vfog_noise_unit(ix + 1, iy, iz + 1);
    const float c011 = vfog_noise_unit(ix, iy + 1, iz + 1), c111 = vfog_noise_unit(ix + 1, iy + 1, iz + 1);
    const float c00 = c000 + (c100 - c000) * tx, c10 = c010 + (c110 - c010) * tx;
    const float c01 = c001 + (c101 - c001) * tx, c11 = c011 + (c111 - c011) * tx;
    const float c0 = c00 + (c10 - c00) * ty, c1 = c01 + (c11 - c01) * ty;
    return c0 + (c1 - c0) * tz;
}

/* The noise factor: 1 - amount + amount * noise, in [1 - amount, 1]. */
static inline float vfog_noise_factor(float noise) {
    return 1.0f - VFOG_NOISE_AMOUNT + VFOG_NOISE_AMOUNT * noise;
}

/* The voxel's extinction: density * alpha * scale * ramp * height * noise / max(e64y - e64x, floor). A zero
   normaliser gives 0, and alpha 0 gives 0, so no fog as the game. */
static inline float vfog_sigma(float density, float alpha, float dist, float py, float e64x, float e64y, float e19y,
                               float floor_value, float falloff, float noise) {
    const float span = e64y - e64x;
    const float denom = span > floor_value ? span : floor_value;
    if (!(denom > 0.0f)) return 0.0f;
    const float rd = vfog_ramp(dist, e64x, e64y, floor_value);
    const float hd = vfog_height(py, e19y, falloff);
    return density * alpha * VFOG_EXTINCTION_SCALE * rd * hd * vfog_noise_factor(noise) / denom;
}

/* The density debug view's grey: 1 - exp(-sigma * distance), 0 for sigma 0. */
static inline float vfog_debug_grey(float sigma) { return 1.0f - expf(-sigma * VFOG_DEBUG_SIGMA_DISTANCE); }

/* The inverse projection of a column: (m * vec4(ndc, depth, 1)), four components, column-major m. */
static inline void vfog_unproject(const float m[16], const float ndc[2], float depth, float out[4]) {
    if (!m || !ndc || !out) return;
    for (int row = 0; row < 4; ++row)
        out[row] = m[row] * ndc[0] + m[4 + row] * ndc[1] + m[8 + row] * depth + m[12 + row];
}

/* The froxel's world point: e19 + normalize(unproject(ndc, dir_depth) - e19) * dist. 1 when written; 0 and no change
   for a NULL pointer or a zero w or a zero direction length. */
static inline int vfog_froxel_world(const float m[16], const float e19[3], const float ndc[2], float dir_depth,
                                    float dist, float out[3]) {
    if (!m || !e19 || !ndc || !out) return 0;
    float clip[4];
    vfog_unproject(m, ndc, dir_depth, clip);
    if (!(fabsf(clip[3]) > 1e-9f)) return 0;
    float dir[3] = {clip[0] / clip[3] - e19[0], clip[1] / clip[3] - e19[1], clip[2] / clip[3] - e19[2]};
    const float len = sqrtf(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
    if (!(len > 1e-9f)) return 0;
    for (int i = 0; i < 3; ++i) out[i] = e19[i] + dir[i] / len * dist;
    return 1;
}

/* The replica colour: S = C.rgb * k and T = 1 - k. The caller gives k = 0 for the sky (stored depth 0), which gives
   S = 0 and T = 1, so the sky keeps the scene colour. A NULL pointer changes nothing. */
static inline void vfog_replica(const float c[3], float k, float out_s[3], float* out_t) {
    if (c == NULL || out_s == NULL || out_t == NULL) return;
    out_s[0] = c[0] * k;
    out_s[1] = c[1] * k;
    out_s[2] = c[2] * k;
    *out_t = 1.0f - k;
}

#endif
