/* SPDX-License-Identifier: GPL-3.0-or-later
   Copyright 2026 the NXAevora contributors */
/* The rules of the volumetric fog pass (gpu/vk/vfog_math.h): the lit program hashes, the bank sizes, the mute of the
   fog alpha, the fog factor and the replica colour. The expected values come from the caller's decisions and the
   board formula, not from the code under test. */
#include "nx/gpu/vk/vfog_math.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

/* The board formula of the fog factor, written from the caller's brief: two saturating ramps of the distance and the
   height, their sum clamped to 1, times the fog alpha; each normaliser is max(range, floor). The height term is the
   absolute world height difference, as the shader passes it. */
static float board_k(float dist, float height, float ex, float ey, float ez, float ew, float floor_value,
                     float alpha) {
    const float denom_d = fmaxf(ey - ex, floor_value);
    const float denom_h = fmaxf(ew - ez, floor_value);
    const float d = denom_d > 0.0f ? (dist - ex) / denom_d : 0.0f;
    const float h = denom_h > 0.0f ? (height - ez) / denom_h : 0.0f;
    const float ramp_d = fminf(fmaxf(d, 0.0f), 1.0f);
    const float ramp_h = fminf(fmaxf(h, 0.0f), 1.0f);
    return fminf(ramp_d + ramp_h, 1.0f) * alpha;
}

static int close_to(float got, float want) { return fabsf(got - want) <= 1e-5f; }

/* The four lit program hashes pass; the P15 and sky hashes do not. */
static void test_lit_program(void) {
    assert(vfog_lit_program(UINT64_C(0x89619027ba43e5d3)) == 1);
    assert(vfog_lit_program(UINT64_C(0xfddd1ce88da11da0)) == 1);
    assert(vfog_lit_program(UINT64_C(0xe02c1a109a77fac4)) == 1);
    assert(vfog_lit_program(UINT64_C(0xf4d83b716644640f)) == 1);
    assert(vfog_lit_program(UINT64_C(0xddb254413349486e)) == 0);
    assert(vfog_lit_program(UINT64_C(0xa3ad6feda202b5fa)) == 0);
}

/* The capture needs 2400 bytes and the mute 1040: one byte less is refused. Bank 4 needs 320 and bank 1 needs 36. */
static void test_banks(void) {
    assert(vfog_bank3_capture_ok(2399u) == 0);
    assert(vfog_bank3_capture_ok(2400u) == 1);
    assert(vfog_bank3_mute_ok(1039u) == 0);
    assert(vfog_bank3_mute_ok(1040u) == 1);
    assert(vfog_bank4_capture_ok(319u) == 0);
    assert(vfog_bank4_capture_ok(320u) == 1);
    assert(vfog_bank1_capture_ok(35u) == 0);
    assert(vfog_bank1_capture_ok(36u) == 1);
}

/* The mute changes the four bytes 1020..1023 of a 2400-byte buffer only: C.r at 1008 and e64 at 1024 stay. A short
   buffer and NULL are refused and change nothing. */
static void test_mute_alpha(void) {
    uint8_t bytes[2400];
    memset(bytes, 0xAB, sizeof bytes);
    const float c[4] = {1.0f, 2.0f, 3.0f, 4.0f};
    const float e64[4] = {5.0f, 6.0f, 7.0f, 8.0f};
    memcpy(bytes + 1008, c, sizeof c);
    memcpy(bytes + 1024, e64, sizeof e64);
    uint8_t before[2400];
    memcpy(before, bytes, sizeof before);
    assert(vfog_mute_alpha(bytes, sizeof bytes) == 1);
    for (int i = 0; i < (int)sizeof bytes; ++i) {
        const uint8_t want = (i >= 1020 && i < 1024) ? 0u : before[i];
        assert(bytes[i] == want);
    }
    float cr, e64x;
    memcpy(&cr, bytes + 1008, sizeof cr);
    memcpy(&e64x, bytes + 1024, sizeof e64x);
    assert(cr == 1.0f);
    assert(e64x == 5.0f);
    memcpy(bytes, before, sizeof bytes);
    assert(vfog_mute_alpha(bytes, 1039u) == 0);
    assert(memcmp(bytes, before, sizeof bytes) == 0);
    assert(vfog_mute_alpha(NULL, sizeof bytes) == 0);
}

/* The fog factor equals the board formula for a nominal case, a case whose distance range is below the floor, a
   clamped case and a zero normaliser. */
static void test_fog_k(void) {
    const float alpha = 0.8f;
    const float nominal = vfog_fog_k(2.5f, 50.0f, -5.0f, 10.0f, 0.0f, 100.0f, 0.5f, alpha);
    assert(close_to(nominal, board_k(2.5f, 50.0f, -5.0f, 10.0f, 0.0f, 100.0f, 0.5f, alpha)));
    assert(close_to(nominal, 0.8f));
    const float below_floor = vfog_fog_k(0.1f, 5.0f, 0.0f, 0.2f, 0.0f, 10.0f, 1.0f, 0.5f);
    assert(close_to(below_floor, board_k(0.1f, 5.0f, 0.0f, 0.2f, 0.0f, 10.0f, 1.0f, 0.5f)));
    assert(close_to(below_floor, 0.3f));
    const float clamped = vfog_fog_k(100.0f, 100.0f, 0.0f, 1.0f, 0.0f, 1.0f, 0.1f, 0.5f);
    assert(close_to(clamped, 0.5f));
    const float zero = vfog_fog_k(3.0f, 4.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.5f);
    assert(close_to(zero, 0.0f));
}

/* The replica output: S = C.rgb * k and T = 1 - k for k = 0, 0.25 and 1. k = 0 is the sky: S = 0 and T = 1. */
static void test_replica(void) {
    const float c[3] = {0.2f, 0.4f, 0.6f};
    const float ks[3] = {0.0f, 0.25f, 1.0f};
    const float want_s[3][3] = {{0.0f, 0.0f, 0.0f}, {0.05f, 0.10f, 0.15f}, {0.2f, 0.4f, 0.6f}};
    for (int i = 0; i < 3; ++i) {
        float s[3];
        float t;
        vfog_replica(c, ks[i], s, &t);
        for (int j = 0; j < 3; ++j) assert(close_to(s[j], want_s[i][j]));
        assert(close_to(t, 1.0f - ks[i]));
    }
    float s[3];
    float t;
    vfog_replica(NULL, 0.0f, s, &t);
    vfog_replica(c, 0.0f, NULL, &t);
    vfog_replica(c, 0.0f, s, NULL);
}

/* The debug view: 0, 1, 2 and 3 stay, and a value out of 0 to 3 gives 0. */
static void test_debug_mode(void) {
    assert(vfog_debug_mode(0) == 0);
    assert(vfog_debug_mode(1) == 1);
    assert(vfog_debug_mode(2) == 2);
    assert(vfog_debug_mode(3) == 3);
    assert(vfog_debug_mode(-1) == 0);
    assert(vfog_debug_mode(4) == 0);
}

/* The slices: d(0) = near, d(64) = far, d strictly grows; the round trip s(d(s)) = s for 0, 17, 63.5 and 64; s(d)
   clamps to 0 below near and to 64 above far. Values from the caller's brief. */
static void test_slices(void) {
    const float near_dist = 0.5f, far_dist = 800.0f, n = 64.0f;
    assert(close_to(vfog_slice_depth(0.0f, near_dist, far_dist, n), near_dist));
    assert(close_to(vfog_slice_depth(n, near_dist, far_dist, n), far_dist));
    float prev = vfog_slice_depth(0.0f, near_dist, far_dist, n);
    for (int s = 1; s <= 64; ++s) {
        const float d = vfog_slice_depth((float)s, near_dist, far_dist, n);
        assert(d > prev);
        prev = d;
    }
    const float want[4] = {0.0f, 17.0f, 63.5f, 64.0f};
    for (int i = 0; i < 4; ++i) {
        const float back = vfog_slice_index(vfog_slice_depth(want[i], near_dist, far_dist, n), near_dist, far_dist, n);
        assert(fabsf(back - want[i]) <= 1e-4f);
    }
    assert(vfog_slice_index(0.1f, near_dist, far_dist, n) == 0.0f);
    assert(vfog_slice_index(2000.0f, near_dist, far_dist, n) == 64.0f);
}

/* The apply's continuous slice of a slice centre is the texel centre (i + 0.5) / 64, for far = 50, 800 and 5000. */
static void test_slice_center(void) {
    const float near_dist = 0.5f, n = 64.0f;
    const float fars[3] = {50.0f, 800.0f, 5000.0f};
    for (int f = 0; f < 3; ++f) {
        const float far_dist = fars[f];
        for (int i = 0; i < 64; ++i) {
            const float centre = (float)i + 0.5f;
            const float back =
                vfog_slice_index(vfog_slice_depth(centre, near_dist, far_dist, n), near_dist, far_dist, n);
            assert(fabsf(back - centre) <= 1e-3f);
        }
    }
}

/* The far range clamps the game's fog end to 50..5000. */
static void test_far(void) {
    assert(close_to(vfog_far(10.0f), 50.0f));
    assert(close_to(vfog_far(800.0f), 800.0f));
    assert(close_to(vfog_far(9000.0f), 5000.0f));
}

/* The density: 0 for alpha 0 and below e64.x, grows with the distance inside the ramp, the height falloff 1 at and
   below the camera and exp(-falloff * 10) at 10 above, and the noise factor stays in [0.7, 1]. */
static void test_density(void) {
    const float e64x = 5.0f, e64y = 105.0f, e19y = 10.0f, floor_value = 0.5f, falloff = 0.1f;
    assert(close_to(vfog_sigma(1.0f, 0.0f, 50.0f, 10.0f, e64x, e64y, e19y, floor_value, falloff, 0.5f), 0.0f));
    assert(close_to(vfog_sigma(1.0f, 1.0f, 4.0f, 10.0f, e64x, e64y, e19y, floor_value, falloff, 0.5f), 0.0f));
    const float s1 = vfog_sigma(1.0f, 1.0f, 50.0f, 10.0f, e64x, e64y, e19y, floor_value, falloff, 0.5f);
    const float s2 = vfog_sigma(1.0f, 1.0f, 80.0f, 10.0f, e64x, e64y, e19y, floor_value, falloff, 0.5f);
    assert(s1 > 0.0f && s2 > s1);
    /* rd = (55 - 5) / 100 = 0.5, hd = 1, noise = 0.7 + 0.3 * 0.5 = 0.85. */
    /* sigma = 1 * 1 * 2.0 * 0.5 * 1 * 0.85 / 100 = 0.0085. */
    assert(close_to(vfog_sigma(1.0f, 1.0f, 55.0f, 10.0f, e64x, e64y, e19y, floor_value, falloff, 0.5f), 0.0085f));
    assert(close_to(vfog_height(10.0f, e19y, falloff), 1.0f));
    assert(close_to(vfog_height(5.0f, e19y, falloff), 1.0f));
    assert(close_to(vfog_height(20.0f, e19y, falloff), expf(-falloff * 10.0f)));
    for (float noise = 0.0f; noise <= 1.0f; noise += 0.05f) {
        const float n = vfog_noise_factor(noise);
        assert(n >= 0.7f - 1e-6f && n <= 1.0f + 1e-6f);
    }
}

/* The noise: the same point gives the same value, and values stay in [0, 1] over a grid of points. */
static void test_noise(void) {
    assert(vfog_noise3(12.3f, -4.5f, 6.7f) == vfog_noise3(12.3f, -4.5f, 6.7f));
    for (float x = -3.0f; x <= 3.0f; x += 0.37f)
        for (float y = -3.0f; y <= 3.0f; y += 0.41f)
            for (float z = -3.0f; z <= 3.0f; z += 0.43f) {
                const float v = vfog_noise3(x, y, z);
                assert(v >= 0.0f && v <= 1.0f);
            }
}

/* The debug grey: 0 for sigma 0, and 1 - exp(-1) for sigma 0.01 (distance 100). */
static void test_debug_grey(void) {
    assert(close_to(vfog_debug_grey(0.0f), 0.0f));
    assert(close_to(vfog_debug_grey(0.01f), 1.0f - expf(-1.0f)));
}

/* The froxel world point: with an identity matrix, a centre column and e19 at the origin, the direction is +z, so a
   distance of 2 gives (0, 0, 2); NULL is refused. */
static void test_froxel_world(void) {
    const float m[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    const float e19[3] = {0.0f, 0.0f, 0.0f};
    const float ndc[2] = {0.0f, 0.0f};
    float out[3] = {9.0f, 9.0f, 9.0f};
    assert(vfog_froxel_world(m, e19, ndc, VFOG_DIR_DEPTH, 2.0f, out) == 1);
    assert(close_to(out[0], 0.0f) && close_to(out[1], 0.0f) && close_to(out[2], 2.0f));
    assert(vfog_froxel_world(NULL, e19, ndc, VFOG_DIR_DEPTH, 2.0f, out) == 0);
    assert(vfog_froxel_world(m, e19, ndc, VFOG_DIR_DEPTH, 2.0f, NULL) == 0);
}

int main(void) {
    test_lit_program();
    test_banks();
    test_mute_alpha();
    test_fog_k();
    test_replica();
    test_debug_mode();
    test_slices();
    test_slice_center();
    test_far();
    test_density();
    test_noise();
    test_debug_grey();
    test_froxel_world();
    puts("vfog_math: ok");
    return 0;
}
