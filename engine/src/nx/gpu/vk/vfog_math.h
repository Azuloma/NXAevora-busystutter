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

/* The debug view: the value 0 to 2, else 0. */
static inline int vfog_debug_mode(int value) { return value >= 0 && value <= 2 ? value : 0; }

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
