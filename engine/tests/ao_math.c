/* SPDX-License-Identifier: GPL-3.0-or-later
   Copyright 2026 the NXAevora contributors */
/* The rules of the ambient occlusion pass (gpu/vk/ao_math.h): the XeGTAO constants of a frame from the game's
   projection, depth and jitter, the quality table, the AO size, the active test, the draw that runs the pass and the
   jitter scale. The expected values come from the formulas in the comments, not from the code under test. */
#include "nx/gpu/vk/ao_math.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The game's projection at the camera block's +0x80, made from the near plane, the far plane, the y field of view and
   the aspect: word 0 x scale, word 5 y scale, word 10 A, word 11 -1, word 14 B, nothing else. The stored depth is
   (A z + B) / (-z) for a view depth z, so it is 1 at the near plane and 0 at the far one. */
static void game_projection(double near_plane, double far_plane, double fov_y, double aspect, float m[16]) {
    const double tan_half = tan(fov_y * 0.5);
    const double a = near_plane / (far_plane - near_plane);
    memset(m, 0, 16 * sizeof m[0]);
    m[0] = (float)(1.0 / (tan_half * aspect));
    m[5] = (float)(1.0 / tan_half);
    m[10] = (float)a;
    m[11] = -1.0f;
    m[14] = (float)(a * far_plane);
}

/* The raw depth of a view depth d, from the game form (A z + B) / (-z) and the viewport's translate and scale, then
   back through the XeGTAO decode Mul / (Add - raw). The tolerance is the test's own: the translated case loses about
   1.2e-4 at depth 4000, because Add and raw differ by 1.25e-5 there and the float of Add costs that much. */
static void check_depth(const float m[16], float translate, float scale, double tolerance) {
    AoConstants c;
    const float depths[5] = {0.1f, 1.0f, 10.0f, 100.0f, 4000.0f};
    assert(ao_constants(m, translate, scale, 2560, 1440, 0.5f, 1.0f, 0, NULL, &c) ==
           TEMPORAL_PROJECTION_OK);
    for (int i = 0; i < 5; ++i) {
        const double d = (double)depths[i];
        const double s = ((double)m[10] * -d + (double)m[14]) / d;
        const double raw = (double)translate + (double)scale * s;
        const double back = (double)c.DepthUnpackConsts[0] / ((double)c.DepthUnpackConsts[1] - raw);
        assert(fabs(back - d) <= tolerance * d);
    }
}

static void test_constants(void) {
    const double tan_half = tan(50.0 * 3.14159265358979323846 / 360.0);
    const double aspect = 16.0 / 9.0;
    const double tan_x = tan_half * aspect;
    float m[16];
    AoConstants c;
    const float zero_jitter[2] = {0.0f, 0.0f};
    game_projection(0.1, 5000.0, 50.0 * 3.14159265358979323846 / 180.0, aspect, m);
    assert(ao_constants(m, 0.0f, 1.0f, 2560, 1440, 0.5f, 1.0f, 0, zero_jitter, &c) ==
           TEMPORAL_PROJECTION_OK);

    /* The tan of half the y field of view is 1 / word 5, and the NDC to view factors follow XeGTAO.h:164-185. */
    assert(fabs((double)c.CameraTanHalfFOV[1] - tan_half) <= 1e-6);
    assert(fabs((double)c.CameraTanHalfFOV[0] - tan_x) <= 1e-6);
    assert(fabs((double)c.NDCToViewMul[0] - tan_x * 2.0) <= 1e-6);
    assert(fabs((double)c.NDCToViewMul[1] - tan_half * -2.0) <= 1e-6);
    assert(fabs((double)c.NDCToViewAdd[0] - tan_x * -1.0) <= 1e-6);
    assert(fabs((double)c.NDCToViewAdd[1] - tan_half * 1.0) <= 1e-6);
    assert(c.ViewportSize[0] == 2560 && c.ViewportSize[1] == 1440);
    assert(fabs((double)c.ViewportPixelSize[0] - 1.0 / 2560.0) <= 1e-9);
    assert(fabs((double)c.ViewportPixelSize[1] - 1.0 / 1440.0) <= 1e-9);
    assert(fabs((double)c.NDCToViewMul_x_PixelSize[0] - tan_x * 2.0 / 2560.0) <= 1e-9);
    assert(fabs((double)c.NDCToViewMul_x_PixelSize[1] - tan_half * -2.0 / 1440.0) <= 1e-9);

    /* The upstream defaults, the strength and the fixed noise index. */
    assert(fabs((double)c.EffectRadius - 0.5) <= 1e-6);
    assert(fabs((double)c.EffectFalloffRange - 0.615) <= 1e-6);
    assert(fabs((double)c.RadiusMultiplier - 1.457) <= 1e-6);
    assert(fabs((double)c.SampleDistributionPower - 2.0) <= 1e-6);
    assert(fabs((double)c.ThinOccluderCompensation - 0.0) <= 1e-6);
    assert(fabs((double)c.DepthMIPSamplingOffset - 3.30) <= 1e-6);
    assert(fabs((double)c.DenoiseBlurBeta - 1.2) <= 1e-6);
    assert(c.Padding0 == 0.0f);
    assert(fabs((double)c.FinalValuePower - 2.2) <= 1e-6);
    assert(ao_constants(m, 0.0f, 1.0f, 2560, 1440, 0.5f, 0.5f, 0, zero_jitter, &c) == TEMPORAL_PROJECTION_OK);
    assert(fabs((double)c.FinalValuePower - 2.2 * 0.5) <= 1e-6);
    assert(c.NoiseIndex == 0);
    /* The noise index is fixed in every mode, with and without a temporal resolve. */
    assert(ao_constants(m, 0.0f, 1.0f, 2560, 1440, 0.5f, 0.5f, 1, zero_jitter, &c) == TEMPORAL_PROJECTION_OK);
    assert(c.NoiseIndex == 0);

    /* The depth of the frame, in view units, with no translate and scale and with both. */
    check_depth(m, 0.0f, 1.0f, 1e-4);
    check_depth(m, 0.25f, 0.5f, 2e-4);
}

static void test_constants_refusal(void) {
    float m[16];
    AoConstants c;
    const AoConstants zero = {0};
    const float zero_jitter[2] = {0.0f, 0.0f};
    game_projection(0.1, 5000.0, 50.0 * 3.14159265358979323846 / 180.0, 16.0 / 9.0, m);
    assert(AO_CONSTANTS_INPUT > TEMPORAL_PROJECTION_FLOATS);

    /* A word 11 that is not -1 comes back as the projection's own code, and the block is all zero. */
    m[11] = 0.0f;
    memset(&c, 0xCD, sizeof c);
    assert(ao_constants(m, 0.0f, 1.0f, 2560, 1440, 0.5f, 1.0f, 0, zero_jitter, &c) == TEMPORAL_PROJECTION_W);
    assert(memcmp(&c, &zero, sizeof c) == 0);
    m[11] = -1.0f;

    /* A size below 1, a scale of 0 or not finite, and a missing block are this function's own refusal. */
    assert(ao_constants(m, 0.0f, 1.0f, 0, 1440, 0.5f, 1.0f, 0, zero_jitter, &c) == AO_CONSTANTS_INPUT);
    assert(memcmp(&c, &zero, sizeof c) == 0);
    assert(ao_constants(m, 0.0f, 1.0f, 2560, -1, 0.5f, 1.0f, 0, zero_jitter, &c) == AO_CONSTANTS_INPUT);
    assert(ao_constants(m, 0.0f, 0.0f, 2560, 1440, 0.5f, 1.0f, 0, zero_jitter, &c) == AO_CONSTANTS_INPUT);
    assert(ao_constants(m, 0.0f, (float)NAN, 2560, 1440, 0.5f, 1.0f, 0, zero_jitter, &c) == AO_CONSTANTS_INPUT);
    assert(ao_constants(NULL, 0.0f, 1.0f, 2560, 1440, 0.5f, 1.0f, 0, zero_jitter, &c) == AO_CONSTANTS_INPUT);
    assert(ao_constants(m, 0.0f, 1.0f, 2560, 1440, 0.5f, 1.0f, 0, zero_jitter, NULL) == AO_CONSTANTS_INPUT);
}

/* The AO reconstruction reads the scene depth drawn with the host jitter: the ray of a pixel centre in the jittered
   image is the ray of the projection without the jitter at NDC minus the jitter, because the host shifts clip x and y
   by jitter * w. The expected values are the projection's terms, not the code under test. */
static void test_jitter(void) {
    const double pi = 3.14159265358979323846;
    const double tan_half = tan(50.0 * pi / 360.0);
    const double aspect = 16.0 / 9.0;
    const double tan_x = tan_half * aspect;
    const float jitter[2] = {0.013f, -0.007f};
    const float zero_jitter[2] = {0.0f, 0.0f};
    float m[16];
    AoConstants base, off, zero;
    game_projection(0.1, 5000.0, 50.0 * pi / 180.0, aspect, m);

    /* Without a temporal resolve, or with a zero jitter, the terms are today's. */
    assert(ao_constants(m, 0.0f, 1.0f, 2560, 1440, 0.5f, 1.0f, 0, zero_jitter, &base) == TEMPORAL_PROJECTION_OK);
    assert(ao_constants(m, 0.0f, 1.0f, 2560, 1440, 0.5f, 1.0f, 0, jitter, &off) == TEMPORAL_PROJECTION_OK);
    assert(memcmp(&base, &off, sizeof base) == 0);
    assert(ao_constants(m, 0.0f, 1.0f, 2560, 1440, 0.5f, 1.0f, 1, zero_jitter, &zero) == TEMPORAL_PROJECTION_OK);
    assert(memcmp(&base, &zero, sizeof base) == 0);
    assert(fabs((double)base.NDCToViewAdd[0] - tan_x * -1.0) <= 1e-6);
    assert(fabs((double)base.NDCToViewAdd[1] - tan_half * 1.0) <= 1e-6);

    /* With the temporal resolve the ray of a pixel centre is the unjittered ray at NDC minus the jitter. */
    assert(ao_constants(m, 0.0f, 1.0f, 2560, 1440, 0.5f, 1.0f, 1, jitter, &off) == TEMPORAL_PROJECTION_OK);
    const double us[3] = {0.0, 0.5, 1.0};
    const double vs[3] = {0.0, 0.5, 1.0};
    for (int i = 0; i < 3; ++i) {
        const double ndc_x = 2.0 * us[i] - 1.0;
        const double ndc_y = 2.0 * vs[i] - 1.0;
        const double want_x = tan_x * (ndc_x - (double)jitter[0]);
        const double want_y = -tan_half * (ndc_y - (double)jitter[1]);
        const double got_x = (double)off.NDCToViewMul[0] * us[i] + (double)off.NDCToViewAdd[0];
        const double got_y = (double)off.NDCToViewMul[1] * vs[i] + (double)off.NDCToViewAdd[1];
        assert(fabs(got_x - want_x) <= 1e-6);
        assert(fabs(got_y - want_y) <= 1e-6);
    }
}

/* The jitter scale: viewport NDC to the AO source's NDC. With the viewport 2560 x -1440, a 1280 x 720 area doubles
   x and flips and doubles y; an area equal to the scene 2560 x 1440 keeps x and flips y; a zero source, a NaN input
   or a NULL pointer is refused. */
static void test_jitter_source(void) {
    const float jitter[2] = {0.01f, 0.02f};
    const float viewport[4] = {0.0f, 1440.0f, 2560.0f, -1440.0f};
    float out[2] = {-1.0f, -1.0f};
    assert(ao_jitter_source(jitter, viewport, 1280, 720, out) == AO_JITTER_OK);
    assert(fabs((double)out[0] - 0.02) <= 1e-6);
    assert(fabs((double)out[1] + 0.04) <= 1e-6);
    assert(ao_jitter_source(jitter, viewport, 2560, 1440, out) == AO_JITTER_OK);
    assert(fabs((double)out[0] - 0.01) <= 1e-6);
    assert(fabs((double)out[1] + 0.02) <= 1e-6);
    assert(ao_jitter_source(jitter, viewport, 0, 720, out) == AO_JITTER_INPUT);
    assert(ao_jitter_source(jitter, viewport, 1280, 0, out) == AO_JITTER_INPUT);
    const float nan_jitter[2] = {NAN, jitter[1]};
    const float nan_viewport[4] = {viewport[0], viewport[1], viewport[2], NAN};
    assert(ao_jitter_source(nan_jitter, viewport, 1280, 720, out) == AO_JITTER_INPUT);
    assert(ao_jitter_source(jitter, nan_viewport, 1280, 720, out) == AO_JITTER_INPUT);
    assert(ao_jitter_source(NULL, viewport, 1280, 720, out) == AO_JITTER_INPUT);
    assert(ao_jitter_source(jitter, NULL, 1280, 720, out) == AO_JITTER_INPUT);
    assert(ao_jitter_source(jitter, viewport, 1280, 720, NULL) == AO_JITTER_INPUT);
}

/* The Hilbert index of a tile position: 4096 positions of the 64 x 64 tile give 4096 indices below 4096, the tile
   repeats every 64, and the positions of two indices that differ by 1 differ by 1 in exactly one coordinate. */
static void test_hilbert_index(void) {
    static int pos_x[4096];
    static int pos_y[4096];
    static int seen[4096];
    const int area = AO_HILBERT_WIDTH * AO_HILBERT_WIDTH;
    int distinct = 0;
    assert(area == 4096);
    assert(ao_hilbert_index(0, 0) == 0);
    memset(seen, 0, sizeof seen);
    for (uint32_t y = 0; y < (uint32_t)AO_HILBERT_WIDTH; ++y) {
        for (uint32_t x = 0; x < (uint32_t)AO_HILBERT_WIDTH; ++x) {
            const uint32_t index = ao_hilbert_index(x, y);
            assert(index < (uint32_t)area);
            assert(ao_hilbert_index(x + (uint32_t)AO_HILBERT_WIDTH, y) == index);
            if (!seen[index]) distinct++;
            seen[index] = 1;
            pos_x[index] = (int)x;
            pos_y[index] = (int)y;
        }
    }
    /* each of the 4096 indices came from one position, and a step of 1 in the index moves one coordinate by 1 */
    assert(distinct == area);
    for (int index = 0; index < area - 1; ++index) {
        const int dx = pos_x[index + 1] - pos_x[index];
        const int dy = pos_y[index + 1] - pos_y[index];
        assert(abs(dx) + abs(dy) == 1);
    }
}

/* The shorter distance between two fractions of 1. The float product of an index near 4096 and R2 lands within an
   ULP of a whole number at some pixels, so its fraction wraps between 0.9999 and 0; a plain difference shows about 1
   there, though the value is the same. */
static double fract_distance(double a, double b) {
    const double d = a - b;
    return fabs(d - floor(d + 0.5));
}

/* The noise pair of a pixel: 0.5 at the tile's origin with noise index 0, both values in [0, 1), more than 32 values
   of the step component along a row and of the slice component along a column, and 288 index steps a noise index. */
static void test_noise(void) {
    float n[2];
    ao_noise(0, 0, 0, n);
    assert(fabs((double)n[0] - 0.5) <= 1e-6);
    assert(fabs((double)n[1] - 0.5) <= 1e-6);

    int row_values = 0;
    for (uint32_t x = 0; x < (uint32_t)AO_HILBERT_WIDTH; ++x) {
        float a[2];
        ao_noise(x, 0, 0, a);
        assert(a[0] >= 0.0f && a[0] < 1.0f && a[1] >= 0.0f && a[1] < 1.0f);
        int earlier = 0;
        for (uint32_t p = 0; p < x && !earlier; ++p) {
            float b[2];
            ao_noise(p, 0, 0, b);
            if (b[1] == a[1]) earlier = 1;
        }
        if (!earlier) row_values++;
    }
    assert(row_values > 32);

    int column_values = 0;
    for (uint32_t y = 0; y < (uint32_t)AO_HILBERT_WIDTH; ++y) {
        float a[2];
        ao_noise(0, y, 0, a);
        int earlier = 0;
        for (uint32_t p = 0; p < y && !earlier; ++p) {
            float b[2];
            ao_noise(0, p, 0, b);
            if (b[0] == a[0]) earlier = 1;
        }
        if (!earlier) column_values++;
    }
    assert(column_values > 32);

    /* noise index 1 is the scalar index 288 further; the reference is the double product, so the tolerance covers the
       float product's own rounding. The fractions are compared the short way around 1, where the float lands next to a
       whole number. */
    for (uint32_t y = 0; y < (uint32_t)AO_HILBERT_WIDTH; ++y) {
        for (uint32_t x = 0; x < (uint32_t)AO_HILBERT_WIDTH; ++x) {
            const uint32_t index = ao_hilbert_index(x, y) + (uint32_t)AO_NOISE_FRAME_STRIDE;
            const double rx = 0.5 + (double)index * 0.75487766624669276005;
            const double ry = 0.5 + (double)index * 0.5698402909980532659114;
            float a[2];
            ao_noise(x, y, 1, a);
            assert(fract_distance((double)a[0], rx - floor(rx)) <= 1e-3);
            assert(fract_distance((double)a[1], ry - floor(ry)) <= 1e-3);
        }
    }
}

/* The term scale that the main pass divides by and the final denoise multiplies (XeGTAO.h:114). */
static void test_occlusion_term_scale(void) { assert(AO_OCCLUSION_TERM_SCALE == 1.5f); }

/* The denoise passes: the count is 3, only the last one is final, and it keeps the full beta while the others a fifth
   of it. A fifth of 1.2 is 0.24. */
static void test_denoise_passes(void) {
    const float tol = 1e-6f;
    assert(AO_DENOISE_PASSES == 3);
    const float want_beta[3] = {0.24f, 0.24f, 1.2f};
    for (int pass = 0; pass < AO_DENOISE_PASSES; ++pass) {
        const int final = pass == 2;
        assert(ao_denoise_final(pass) == final);
        assert(fabs((double)ao_denoise_beta(1.2f, final) - (double)want_beta[pass]) <= tol);
    }
}

/* The noise index is fixed in every mode, with and without the host TAA. */
static void test_noise_index(void) {
    float m[16];
    AoConstants c;
    const float zero_jitter[2] = {0.0f, 0.0f};
    game_projection(0.1, 5000.0, 50.0 * 3.14159265358979323846 / 180.0, 16.0 / 9.0, m);
    const int temporal[2] = {0, 1};
    for (int i = 0; i < 2; ++i) {
        assert(ao_constants(m, 0.0f, 1.0f, 2560, 1440, 0.5f, 1.0f, temporal[i], zero_jitter, &c) ==
               TEMPORAL_PROJECTION_OK);
        assert(c.NoiseIndex == AO_NOISE_INDEX);
    }
    assert(AO_NOISE_INDEX == 0);
}

/* The spatial weights of the wide blur: 1 at the centre, exp(-0.125) at 1 and exp(-1.125) at 3, symmetric in i. */
static void test_blur_spatial(void) {
    assert(ao_blur_spatial(0) == 1.0f);
    assert(fabs((double)ao_blur_spatial(1) - 0.8824969) <= 1e-4);
    assert(fabs((double)ao_blur_spatial(3) - 0.3246525) <= 1e-4);
    assert(ao_blur_spatial(-1) == ao_blur_spatial(1));
    assert(ao_blur_spatial(-3) == ao_blur_spatial(3));
    assert(AO_BLUR_RADIUS == 3);
}

/* The depth stop of the wide blur at a centre depth of 10: 1 - |zi - zc| / (0.02 * 10 * |i|), floored at 0. */
static void test_blur_depth(void) {
    assert(ao_blur_depth(10.0f, 10.0f, 1) == 1.0f);
    assert(fabs((double)ao_blur_depth(10.0f, 10.1f, 1) - 0.5) <= 1e-4);
    assert(fabs((double)ao_blur_depth(10.0f, 10.1f, 3) - 0.8333) <= 1e-4);
    assert(ao_blur_depth(10.0f, 10.5f, 1) == 0.0f);
    assert(fabs((double)ao_blur_depth(10.0f, 9.9f, 1) - 0.5) <= 1e-4);
    assert(ao_blur_depth(10.0f, 10.0f, 0) == 1.0f);
    assert(fabs((double)ao_blur_depth(10.0f, 10.1f, -1) - 0.5) <= 1e-4); /* a tap left of the centre */
    assert(ao_blur_depth(0.0f, 10.0f, 1) == 0.0f);    /* no positive depth: the tap closes */
    assert(ao_blur_depth(-1.0f, 10.0f, 1) == 0.0f);
    assert(ao_blur_depth(5000.0f, 10.0f, 1) == 0.0f); /* sky next to the foreground */
    assert(ao_blur_depth(10.0f, NAN, 1) == 0.0f);     /* a NaN depth closes the tap */
}

static void test_quality(void) {
    static const int slices[4] = {1, 2, 3, 9};
    static const int steps[4] = {2, 2, 3, 3};
    for (int level = 0; level < 4; ++level) {
        const AoQuality q = ao_quality(level);
        assert(q.slices == slices[level] && q.steps == steps[level]);
    }
    assert(ao_quality(-1).slices == 0 && ao_quality(-1).steps == 0);
    assert(ao_quality(4).slices == 0 && ao_quality(4).steps == 0);
}

static void test_size(void) {
    int w = -1;
    int h = -1;
    ao_size(2560, 1440, 0, &w, &h);
    assert(w == 2560 && h == 1440);
    ao_size(2560, 1440, 1, &w, &h);
    assert(w == 1280 && h == 720);
    ao_size(2561, 1441, 1, &w, &h);
    assert(w == 1281 && h == 721);
    w = 7;
    h = 7;
    ao_size(0, 5, 0, &w, &h);
    assert(w == 0 && h == 0);
    ao_size(2561, 1441, 1, &w, NULL);
    assert(w == 1281);
}

/* The pixel mapping of the passes: AO pixel p is scene pixel origin + p * (half ? 2 : 1), and scene pixel q is AO
   pixel (q - origin) / (half ? 2 : 1). The values are from the rule; C and GLSL divide toward zero. Half of 37 is
   19 and half of 21 is 11 AO pixels, the last at scene pixel 73 and 41. */
static void test_pixels(void) {
    /* full size, the whole scene and an area at 37, 21 */
    assert(ao_scene_pixel(0, 0, 0) == 0);
    assert(ao_scene_pixel(100, 0, 0) == 100);
    assert(ao_scene_pixel(0, 37, 0) == 37);
    assert(ao_scene_pixel(100, 37, 0) == 137);
    assert(ao_ao_pixel(0, 0, 0) == 0);
    assert(ao_ao_pixel(100, 0, 0) == 100);
    assert(ao_ao_pixel(37, 37, 0) == 0);
    assert(ao_ao_pixel(137, 37, 0) == 100);
    /* half size: each AO pixel is two scene pixels */
    assert(ao_scene_pixel(0, 0, 1) == 0);
    assert(ao_scene_pixel(1, 0, 1) == 2);
    assert(ao_scene_pixel(18, 0, 1) == 36);
    assert(ao_ao_pixel(0, 0, 1) == 0);
    assert(ao_ao_pixel(1, 0, 1) == 0);
    assert(ao_ao_pixel(2, 0, 1) == 1);
    assert(ao_ao_pixel(36, 0, 1) == 18);
    assert(ao_ao_pixel(37, 0, 1) == 18);
    /* half size of the 37 x 21 area at 37, 21: 19 x 11 AO pixels */
    int aw = 0;
    int ah = 0;
    ao_size(37, 21, 1, &aw, &ah);
    assert(aw == 19 && ah == 11);
    assert(ao_scene_pixel(0, 37, 1) == 37);
    assert(ao_scene_pixel(18, 37, 1) == 73);
    assert(ao_scene_pixel(0, 21, 1) == 21);
    assert(ao_scene_pixel(10, 21, 1) == 41);
    assert(ao_ao_pixel(37, 37, 1) == 0);
    assert(ao_ao_pixel(38, 37, 1) == 0);
    assert(ao_ao_pixel(39, 37, 1) == 1);
    assert(ao_ao_pixel(73, 37, 1) == 18);
    assert(ao_ao_pixel(41, 21, 1) == 10);
    /* a scene pixel before the origin divides toward zero, as C and GLSL do */
    assert(ao_ao_pixel(36, 37, 1) == 0);
    assert(ao_ao_pixel(36, 37, 0) == -1);
}

static void test_active(void) {
    assert(ao_active(0, 1.0f) == 0);
    assert(ao_active(1, 0.0f) == 0);
    assert(ao_active(1, (float)NAN) == 0);
    assert(ao_active(1, INFINITY) == 0);
    assert(ao_active(1, 1.0f) == 1);
    assert(ao_active(1, 0.5f) == 1);
}

/* The debug view: only the value 1 of ao_debug_view turns the AO mask on. */
static void test_debug_mask(void) {
    assert(ao_debug_mask(0) == 0);
    assert(ao_debug_mask(1) == 1);
    assert(ao_debug_mask(2) == 0);
    assert(ao_debug_mask(-1) == 0);
}

/* The depth size is 0 x 0 for a draw without a depth target. */
static AoDraw Draw(uint64_t color0, int w, int h, int components, uint64_t depth, int depth_w, int depth_h,
                   int depth_write, int pass, int gbuffer) {
    AoDraw draw;
    draw.color0 = color0;
    draw.w = w;
    draw.h = h;
    draw.components = components;
    draw.depth = depth;
    draw.depth_w = depth_w;
    draw.depth_h = depth_h;
    draw.depth_write = depth_write;
    draw.pass = pass;
    draw.gbuffer = gbuffer;
    return draw;
}

/* ao_hook_step of a draw made here: C has no address of a returned struct. */
static int Step(AoHook* hook, AoDraw draw) { return ao_hook_step(hook, &draw); }

/* The draws of a field frame before the hook: pass 5 is the G-buffer draw with no target in colour slot 0, pass 6
   adds to it with no slot 0, passes 8 to 10 write other targets, and the first draw of pass 11 lights the scene colour
   S at the G-buffer depth. */
static void frame_to_lit(AoHook* hook, uint64_t s, uint64_t z) {
    ao_hook_reset(hook);
    assert(Step(hook, Draw(0, 0, 0, 0, z, 1920, 1080, 1, 5, 1)) == 0);
    assert(hook->depth == z && hook->depth_w == 1920 && hook->depth_h == 1080 && hook->gbuffer_pass == 5);
    assert(hook->lit == 0);
    assert(Step(hook, Draw(0, 0, 0, 0, z, 1920, 1080, 0, 6, 0)) == 0);
    assert(Step(hook, Draw(0x5800, 1920, 1080, 1, z, 1920, 1080, 0, 8, 0)) == 0);
    assert(Step(hook, Draw(0x5900, 1920, 1080, 1, z, 1920, 1080, 0, 9, 0)) == 0);
    assert(Step(hook, Draw(0x5a00, 1920, 1080, 1, z, 1920, 1080, 0, 10, 0)) == 0);
    assert(Step(hook, Draw(s, 1920, 1080, 4, z, 1920, 1080, 0, 11, 0)) == 0);
    assert(hook->lit == s && hook->lit_pass == 11 && hook->fired == 0);
}

static void test_hook(void) {
    const uint64_t s = 0x2000;
    const uint64_t z = 0x1000;
    AoHook hook;

    /* Before the G-buffer draw no draw fires, even one that writes at the depth 0 the hook has not seen. */
    ao_hook_reset(&hook);
    assert(hook.gbuffer_pass == AO_NO_PASS && hook.fired == 0);
    assert(Step(&hook, Draw(s, 0, 0, 4, 0, 0, 0, 0, 1, 0)) == 0);
    assert(hook.lit == 0 && hook.fired == 0);

    /* The field frame: the draws 2 and 3 of pass 11 and the 480 x 270 draw of pass 12 do not fire; the first draw of
       pass 13 into the lit colour at the G-buffer depth fires, whether it writes depth or not, and no later draw of
       the frame fires again. */
    frame_to_lit(&hook, s, z);
    assert(Step(&hook, Draw(s, 1920, 1080, 4, z, 1920, 1080, 0, 11, 0)) == 0);
    assert(Step(&hook, Draw(s, 1920, 1080, 4, z, 1920, 1080, 0, 11, 0)) == 0);
    assert(hook.fired == 0);
    assert(Step(&hook, Draw(0x7000, 480, 270, 4, 0, 0, 0, 0, 12, 0)) == 0);
    assert(hook.fired == 0);
    assert(Step(&hook, Draw(s, 1920, 1080, 4, z, 1920, 1080, 0, 13, 0)) == 1);
    assert(hook.fired == 1);
    assert(Step(&hook, Draw(s, 1920, 1080, 4, z, 1920, 1080, 1, 13, 0)) == 0);
    assert(Step(&hook, Draw(s, 1920, 1080, 4, z, 1920, 1080, 0, 14, 0)) == 0);

    /* The reset of the present lets the next frame fire again. */
    frame_to_lit(&hook, s, z);
    assert(Step(&hook, Draw(s, 1920, 1080, 4, z, 1920, 1080, 0, 13, 0)) == 1);

    /* A draw into another colour or into the lit colour with another depth in pass 13 does not fire; the next draw
       into the lit colour at the G-buffer depth fires. */
    frame_to_lit(&hook, s, z);
    assert(Step(&hook, Draw(0x7100, 1920, 1080, 4, z, 1920, 1080, 0, 13, 0)) == 0);
    assert(hook.fired == 0);
    assert(Step(&hook, Draw(s, 1920, 1080, 4, z + 1, 1920, 1080, 0, 13, 0)) == 0);
    assert(hook.fired == 0);
    assert(Step(&hook, Draw(s, 1920, 1080, 4, z, 1920, 1080, 0, 13, 0)) == 1);

    /* A draw of the lit colour at the G-buffer depth in the lit pass does not fire; one in a later pass does. */
    frame_to_lit(&hook, s, z);
    assert(Step(&hook, Draw(s, 1920, 1080, 4, z, 1920, 1080, 0, 11, 0)) == 0);
    assert(hook.fired == 0);
    assert(Step(&hook, Draw(s, 1920, 1080, 4, z, 1920, 1080, 0, 13, 0)) == 1);

    /* The lit draw alone does not fire. */
    frame_to_lit(&hook, s, z);
    assert(hook.fired == 0);

    /* The R8 pass 8 (1 channel) alone does not fire. */
    ao_hook_reset(&hook);
    assert(Step(&hook, Draw(0x3000, 1920, 1080, 4, z, 1920, 1080, 1, 5, 1)) == 0);
    assert(Step(&hook, Draw(0x5800, 1920, 1080, 1, z, 1920, 1080, 0, 8, 0)) == 0);
    assert(Step(&hook, Draw(0x5900, 1920, 1080, 1, z, 1920, 1080, 0, 9, 0)) == 0);
    assert(hook.lit == 0 && hook.fired == 0);

    /* A lit draw with another depth, another size or fewer channels in a later pass does not become the hook; the
       next valid one does, and only a draw of a later pass fires. */
    ao_hook_reset(&hook);
    assert(Step(&hook, Draw(0x3000, 1920, 1080, 4, z, 1920, 1080, 1, 5, 1)) == 0);
    assert(Step(&hook, Draw(s, 1920, 1080, 4, z + 1, 1920, 1080, 0, 9, 0)) == 0);
    assert(Step(&hook, Draw(s, 1920, 1080, 4, 0, 0, 0, 0, 9, 0)) == 0);
    assert(hook.lit == 0);
    assert(Step(&hook, Draw(s, 1280, 720, 4, z, 1920, 1080, 0, 9, 0)) == 0);
    assert(hook.lit == 0);
    assert(Step(&hook, Draw(s, 1920, 1080, 2, z, 1920, 1080, 0, 9, 0)) == 0);
    assert(hook.lit == 0);
    assert(Step(&hook, Draw(s, 1920, 1080, 4, z, 1920, 1080, 0, 9, 0)) == 0);
    assert(hook.lit == s);
    assert(Step(&hook, Draw(s, 1920, 1080, 4, z, 1920, 1080, 0, 9, 0)) == 0);
    assert(hook.fired == 0);
    assert(Step(&hook, Draw(s, 1920, 1080, 4, z, 1920, 1080, 0, 10, 0)) == 1);
}

/* The game's field frame: pass 5 is the G-buffer (no colour slot 0) with its depth, pass 6 adds to it with no slot
   0, passes 8 to 10 write other targets, pass 11 writes the scene colour S three times with the G-buffer depth
   bound and not written, pass 12 is a 480 x 270 draw with no depth, and pass 13 writes S with the depth written.
   The hook fires at the first draw of pass 13, one time. */
static void test_hook_game(void) {
    const uint64_t s = 0x2000;
    const uint64_t z = 0x1000;
    AoHook hook;

    ao_hook_reset(&hook);
    assert(Step(&hook, Draw(0, 0, 0, 0, z, 1920, 1080, 1, 5, 1)) == 0);
    assert(hook.depth == z && hook.depth_w == 1920 && hook.depth_h == 1080 && hook.gbuffer_pass == 5);
    assert(Step(&hook, Draw(0, 0, 0, 0, z, 1920, 1080, 1, 6, 0)) == 0);
    assert(Step(&hook, Draw(0, 0, 0, 0, z, 1920, 1080, 0, 7, 0)) == 0);
    assert(hook.lit == 0);
    assert(Step(&hook, Draw(0x5800, 960, 540, 4, 0, 0, 0, 0, 8, 0)) == 0);
    assert(Step(&hook, Draw(0x5900, 1920, 1080, 1, 0, 0, 0, 0, 9, 0)) == 0);
    assert(Step(&hook, Draw(0x5a00, 1920, 1080, 1, 0, 0, 0, 0, 10, 0)) == 0);
    assert(Step(&hook, Draw(s, 1920, 1080, 4, z, 1920, 1080, 0, 11, 0)) == 0);
    assert(hook.lit == s && hook.lit_pass == 11 && hook.fired == 0);
    assert(Step(&hook, Draw(s, 1920, 1080, 4, z, 1920, 1080, 0, 11, 0)) == 0);
    assert(Step(&hook, Draw(s, 1920, 1080, 4, z, 1920, 1080, 0, 11, 0)) == 0);
    assert(hook.fired == 0);
    assert(Step(&hook, Draw(0x6000, 480, 270, 4, 0, 0, 0, 0, 12, 0)) == 0);
    assert(hook.fired == 0);
    assert(Step(&hook, Draw(s, 1920, 1080, 4, z, 1920, 1080, 1, 13, 0)) == 1);
    assert(hook.fired == 1);
    assert(Step(&hook, Draw(s, 1920, 1080, 4, z, 1920, 1080, 1, 13, 0)) == 0);

    /* A depth target of another size than the lit draw keeps the hook off. */
    ao_hook_reset(&hook);
    assert(Step(&hook, Draw(0, 0, 0, 0, z, 1280, 720, 1, 5, 1)) == 0);
    assert(hook.depth_w == 1280 && hook.depth_h == 720);
    assert(Step(&hook, Draw(s, 1920, 1080, 4, z, 1920, 1080, 0, 9, 0)) == 0);
    assert(hook.lit == 0);
    assert(Step(&hook, Draw(s, 1920, 1080, 4, z, 1920, 1080, 0, 11, 0)) == 0);
    assert(hook.fired == 0);
}

/* Each level is half of the level above rounded down, at least 1: 2560 and 1440 halve evenly, 1281 and 721 end at
   80 and 45, and a size of 1 stays 1 at every level. */
static void test_mip(void) {
    static const int wide[5] = {2560, 1280, 640, 320, 160};
    static const int tall[5] = {1440, 720, 360, 180, 90};
    static const int odd_w[5] = {1281, 640, 320, 160, 80};
    static const int odd_h[5] = {721, 360, 180, 90, 45};
    for (int level = 0; level < AO_DEPTH_MIPS; ++level) {
        assert(ao_mip_size(2560, level) == wide[level]);
        assert(ao_mip_size(1440, level) == tall[level]);
        assert(ao_mip_size(1281, level) == odd_w[level]);
        assert(ao_mip_size(721, level) == odd_h[level]);
        assert(ao_mip_size(1, level) == 1);
    }
    assert(ao_mip_size(0, 0) == 0);
    assert(ao_mip_size(2560, -1) == 0);
    assert(ao_mip_size(2560, AO_DEPTH_MIPS) == 0);
}

/* The workgroups of a 16 x 16 pass: ceil(size / 16). 81 texels take 6 groups, 16 take 1 and 17 take 2. */
static void test_groups(void) {
    assert(ao_groups(2560, 16) == 160);
    assert(ao_groups(1440, 16) == 90);
    assert(ao_groups(1281, 16) == 81);
    assert(ao_groups(721, 16) == 46);
    assert(ao_groups(81, 16) == 6);
    assert(ao_groups(16, 16) == 1);
    assert(ao_groups(17, 16) == 2);
    assert(ao_groups(0, 16) == 0);
    assert(ao_groups(100, 0) == 0);
}

static AoPassKey PassKey(int kind, int n, int has_depth, uint64_t depth, uint64_t c0, uint64_t c1) {
    AoPassKey k = {0};
    k.valid = 1;
    k.kind = kind;
    k.n = n;
    k.has_depth = has_depth;
    k.depth = depth;
    k.color[0] = c0;
    k.color[1] = c1;
    return k;
}

/* The census's rule: kind, count, depth and each colour target. A draw_texture (kind 1) after a draw is another
   pass, and a pass with the same targets but 2 colour slots is another pass too. */
static void test_pass(void) {
    const AoPassKey a = PassKey(0, 2, 1, 0x1000, 0x2000, 0x3000);
    AoPassKey b = a;
    assert(ao_pass_changed(&a, &b) == 0);
    assert(ao_pass_changed(NULL, &a) == 1);
    assert(ao_pass_changed(&a, NULL) == 1);
    b.valid = 0;
    assert(ao_pass_changed(&b, &a) == 1);
    b = a;
    b.kind = 1;
    assert(ao_pass_changed(&a, &b) == 1);
    b = a;
    b.n = 1;
    assert(ao_pass_changed(&a, &b) == 1);
    b = a;
    b.has_depth = 0;
    assert(ao_pass_changed(&a, &b) == 1);
    b = a;
    b.depth = 0x1004;
    assert(ao_pass_changed(&a, &b) == 1);
    b = a;
    b.color[0] = 0x2004;
    assert(ao_pass_changed(&a, &b) == 1);
    b = a;
    b.color[1] = 0x3004;
    assert(ao_pass_changed(&a, &b) == 1);
    /* a third slot that is not in the key does not count */
    b = a;
    b.color[2] = 0x4000;
    assert(ao_pass_changed(&a, &b) == 0);
}

/* The fog factor of the lit draw: the distance and height ramps, their sum clamped and the fog alpha. The ramps are
   (dist - e64.x) / max(e64.y - e64.x, floor) and (height - e64.z) / max(e64.w - e64.z, floor). */
static void test_fog_k(void) {
    const float tol = 1e-6f;

    /* e64 = {100, 300, 50, 150} spans 200 and 100; (200,0) is 0.5 + 0 and (150,75) is 0.25 + 0.25. */
    assert(fabs((double)ao_fog_k(50.0f, 0.0f, 100.0f, 300.0f, 50.0f, 150.0f, 1.0f, 1.0f) - 0.0) <= tol);
    assert(fabs((double)ao_fog_k(200.0f, 0.0f, 100.0f, 300.0f, 50.0f, 150.0f, 1.0f, 1.0f) - 0.5) <= tol);
    assert(fabs((double)ao_fog_k(150.0f, 75.0f, 100.0f, 300.0f, 50.0f, 150.0f, 1.0f, 1.0f) - 0.5) <= tol);
    assert(fabs((double)ao_fog_k(200.0f, 100.0f, 100.0f, 300.0f, 50.0f, 150.0f, 1.0f, 1.0f) - 1.0) <= tol);
    assert(fabs((double)ao_fog_k(300.0f, 150.0f, 100.0f, 300.0f, 50.0f, 150.0f, 1.0f, 1.0f) - 1.0) <= tol);
    assert(fabs((double)ao_fog_k(1000.0f, 1000.0f, 100.0f, 300.0f, 50.0f, 150.0f, 1.0f, 1.0f) - 1.0) <= tol);
    /* The fog alpha scales the clamped sum: 1 * 0.5. */
    assert(fabs((double)ao_fog_k(200.0f, 100.0f, 100.0f, 300.0f, 50.0f, 150.0f, 1.0f, 0.5f) - 0.5) <= tol);

    /* Degenerate spans of 0 take the floor 1: (100.5,50.5) is 0.5 + 0.5, and (101,51) is 1 + 1 clamped. */
    assert(fabs((double)ao_fog_k(100.0f, 50.0f, 100.0f, 100.0f, 50.0f, 50.0f, 1.0f, 1.0f) - 0.0) <= tol);
    assert(fabs((double)ao_fog_k(101.0f, 51.0f, 100.0f, 100.0f, 50.0f, 50.0f, 1.0f, 1.0f) - 1.0) <= tol);
    assert(fabs((double)ao_fog_k(100.5f, 50.5f, 100.0f, 100.0f, 50.0f, 50.0f, 1.0f, 1.0f) - 1.0) <= tol);

    /* Spans of 0.5 are below the floor 1: (100.25,50.25) is 0.25/1 + 0.25/1 = 0.5, and (101,51) is 1 + 1 clamped. */
    assert(fabs((double)ao_fog_k(100.25f, 50.25f, 100.0f, 100.5f, 50.0f, 50.5f, 1.0f, 1.0f) - 0.5) <= tol);
    assert(fabs((double)ao_fog_k(101.0f, 51.0f, 100.0f, 100.5f, 50.0f, 50.5f, 1.0f, 1.0f) - 1.0) <= tol);

    /* Below both ramps the factor is 0. */
    assert(fabs((double)ao_fog_k(0.0f, 0.0f, 100.0f, 300.0f, 50.0f, 150.0f, 1.0f, 1.0f) - 0.0) <= tol);

    assert(fabs((double)ao_fog_k(110.0f, 60.0f, 100.0f, 100.0f, 50.0f, 50.0f, 0.0f, 1.0f) - 0.0) <= tol);
}

/* The inverse of ao_normal_decode's packing (the game's writer): the octahedral projection of a unit normal, the fold
   for z < 0, then two 12-bit values in R, G (high nibble) and the G low nibble, B. The test's own source, not the
   decode's steps. */
static void encode_normal(const float n[3], float t[3]) {
    const float l1 = fabsf(n[0]) + fabsf(n[1]) + fabsf(n[2]);
    float px = l1 > 0.0f ? n[0] / l1 : 0.0f;
    float py = l1 > 0.0f ? n[1] / l1 : 0.0f;
    if (n[2] < 0.0f) {
        const float sx = px < 0.0f ? -1.0f : 1.0f, sy = py < 0.0f ? -1.0f : 1.0f;
        const float ax = fabsf(px), ay = fabsf(py);
        px = sx * (1.0f - ay);
        py = sy * (1.0f - ax);
    }
    const unsigned x12 = (unsigned)floorf((px * 0.5f + 0.5f) * 4095.0f + 0.5f);
    const unsigned y12 = (unsigned)floorf((py * 0.5f + 0.5f) * 4095.0f + 0.5f);
    t[0] = (float)(x12 >> 4) / 255.0f;
    t[1] = (float)(((x12 & 0xFu) << 4) | (y12 >> 8)) / 255.0f;
    t[2] = (float)(y12 & 0xFFu) / 255.0f;
}

/* The grass card writes world up (127/255, 1, 254/255) (the explorer report). With S = 2/4095 the two 12-bit values
   are 2047 and 4094, half a step from the zero of x, so the result is (0,1,0) within that half step 1/4095. */
static void test_normal_decode(void) {
    const float tol = 1e-3f;
    float n[3], t[3];
    assert(ao_normal_decode(127.0f / 255.0f, 1.0f, 254.0f / 255.0f, 2.0f / 4095.0f, n));
    assert(fabs((double)n[0]) <= tol && fabs((double)n[1] - 1.0) <= tol && fabs((double)n[2]) <= tol);

    /* A unit normal with z >= 0 survives the encode and the decode. */
    const float up[3] = {0.5f, 0.5f, 0.7071f};
    encode_normal(up, t);
    assert(ao_normal_decode(t[0], t[1], t[2], 2.0f / 4095.0f, n));
    for (int i = 0; i < 3; i++) assert(fabs((double)n[i] - (double)up[i]) <= tol);

    /* The fold: the same x and y with z < 0 keeps its negative z after the decode. */
    const float down[3] = {0.5f, 0.5f, -0.7071f};
    encode_normal(down, t);
    assert(ao_normal_decode(t[0], t[1], t[2], 2.0f / 4095.0f, n));
    for (int i = 0; i < 3; i++) assert(fabs((double)n[i] - (double)down[i]) <= tol);

    /* A zero scale or a non-finite texel is refused. */
    assert(!ao_normal_decode(0.0f, 0.0f, 0.0f, 0.0f, n));
    assert(!ao_normal_decode(0.0f, 0.0f, (float)NAN, 2.0f / 4095.0f, n));
}

/* The view helper: identity keeps a normal, a +90 degree rotation about z sends x to y. The matrix is column-major,
   the same 9 floats the shader's mat3 holds. VP = P gives the identity view whatever the projection's 3x3. */
static void test_normal_view(void) {
    const float identity[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
    const float rot_z[9] = {0, 1, 0, -1, 0, 0, 0, 0, 1};
    const float n[3] = {1.0f, 0.0f, 0.0f};
    float out[3], v3[9];
    ao_normal_view(identity, n, out);
    assert(fabs((double)out[0] - 1.0) <= 1e-6 && fabs((double)out[1]) <= 1e-6 && fabs((double)out[2]) <= 1e-6);
    ao_normal_view(rot_z, n, out);
    assert(fabs((double)out[0]) <= 1e-6 && fabs((double)out[1] - 1.0) <= 1e-6 && fabs((double)out[2]) <= 1e-6);

    /* The game's view z is negative in front, so XeGTAO's frame gives a +z world normal the view normal -z. */
    const float nz[3] = {0.0f, 0.0f, 1.0f};
    ao_normal_view(identity, nz, out);
    assert(fabs((double)out[0]) <= 1e-6 && fabs((double)out[1]) <= 1e-6 && fabs((double)out[2] + 1.0) <= 1e-6);
    ao_normal_view(rot_z, nz, out);
    assert(fabs((double)out[0]) <= 1e-6 && fabs((double)out[1]) <= 1e-6 && fabs((double)out[2] + 1.0) <= 1e-6);

    float vp[16] = {0}, p[16] = {0};
    vp[0] = 2.0f; vp[5] = 3.0f; vp[10] = 4.0f; vp[15] = 1.0f;
    p[0] = 2.0f; p[5] = 3.0f; p[10] = 4.0f; p[15] = 1.0f;
    assert(ao_normal_view_matrix(vp, p, v3));
    for (int i = 0; i < 9; i++) assert(fabs((double)v3[i] - (double)identity[i]) <= 1e-6);
    ao_normal_view(v3, n, out);
    assert(fabs((double)out[0] - 1.0) <= 1e-6);

    /* A real rotation and a perspective projection, so that the order and the transpose of the product matter. V is a
       90 degree rotation about y and a translation (2, 3, 4) in row 3 (row-vector). P is the game's form: word 0 and 5
       the scales, word 10 A, word 11 -1, word 14 B. vp = V * P by hand, row-vector: row 0 = (0, 0, 4, -1),
       row 1 = (0, 3, 0, 0), row 2 = (-2, 0, 0, 0), row 3 = (4, 9, 21, -4). The upper-left 3x3 of V is the rotation. */
    const float rot_v[16] = {0, 0, 1, 0, 0, 1, 0, 0, -1, 0, 0, 0, 2, 3, 4, 1};
    const float persp_p[16] = {2, 0, 0, 0, 0, 3, 0, 0, 0, 0, 4, -1, 0, 0, 5, 0};
    const float rot_vp[16] = {0, 0, 4, -1, 0, 3, 0, 0, -2, 0, 0, 0, 4, 9, 21, -4};
    const float rot_expect[9] = {0, 0, 1, 0, 1, 0, -1, 0, 0};
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++)
            assert(fabs((double)rot_expect[3 * r + c] - (double)rot_v[4 * r + c]) <= 1e-6);
    assert(ao_normal_view_matrix(rot_vp, persp_p, v3));
    for (int i = 0; i < 9; i++) assert(fabs((double)v3[i] - (double)rot_expect[i]) <= 1e-6);

    /* A projection with no 3x3 volume is refused. */
    float flat[16] = {0};
    assert(!ao_normal_view_matrix(vp, flat, v3));
}

/* The 3x3 normal blur's depth weight: 1 at the same depth, 0.5 at half the 0.2 tolerance of a depth of 10,
   0 at the tolerance, and 0 for a non-positive center. */
static void test_normal_blur_weight(void) {
    const float tol = 1e-5f;
    assert(fabs((double)ao_normal_blur_weight(10.0f, 10.0f) - 1.0) <= tol);
    assert(fabs((double)ao_normal_blur_weight(10.0f, 10.1f) - 0.5) <= tol);
    assert(fabs((double)ao_normal_blur_weight(10.0f, 10.2f) - 0.0) <= tol);
    assert(fabs((double)ao_normal_blur_weight(10.0f, 9.9f) - 0.5) <= tol);
    assert(fabs((double)ao_normal_blur_weight(10.0f, 20.0f) - 0.0) <= tol);
    assert(fabs((double)ao_normal_blur_weight(0.0f, 10.0f) - 0.0) <= tol);
}

int main(void) {
    test_constants();
    test_constants_refusal();
    test_jitter();
    test_jitter_source();
    test_quality();
    test_size();
    test_pixels();
    test_active();
    test_debug_mask();
    test_hook();
    test_hook_game();
    test_mip();
    test_groups();
    test_pass();
    test_fog_k();
    test_normal_decode();
    test_normal_view();
    test_normal_blur_weight();
    test_hilbert_index();
    test_noise();
    test_noise_index();
    test_occlusion_term_scale();
    test_denoise_passes();
    test_blur_spatial();
    test_blur_depth();
    puts("ao_math: ok");
    return 0;
}
