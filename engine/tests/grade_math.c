/* SPDX-License-Identifier: GPL-3.0-or-later
   Copyright 2026 the NXAevora contributors */
/* The rules of the colour grade (gpu/vk/grade_math.h): the four settings' neutral values, U and u, saturation,
   contrast, brightness and temperature, and the change of the look bank. The expected values come from the caller's
   decisions, not from the code under test. */
#include "nx/gpu/vk/grade_math.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#define TOLERANCE 1e-6f

static float absolute(float value) { return value < 0.0f ? -value : value; }

static void near(float got, float want) { assert(absolute(got - want) <= TOLERANCE); }

/* Apply the bank to an input by the caller's layout: the float at +0x10 * j + 4 * i is the weight of input j on
   output i, and the offset of output i is at +0x30 + 4 * i. */
static void bank_rgb(const float bank[GRADE_LOOK_FLOATS], const float in[3], float out[3]) {
    for (int i = 0; i < 3; ++i) out[i] = bank[GRADE_MATRIX_FLOATS + i];
    for (int j = 0; j < 3; ++j)
        for (int i = 0; i < 3; ++i) out[i] += bank[4 * j + i] * in[j];
}

/* The identity game matrix and no offset. */
static void identity_bank(float bank[GRADE_LOOK_FLOATS]) {
    memset(bank, 0, sizeof(float) * GRADE_LOOK_FLOATS);
    bank[0] = bank[5] = bank[10] = 1.0f;
    bank[15] = 1.0f;
}

/* The four settings applied to the identity game matrix and an input. */
static void apply_settings(float saturation, float contrast, float brightness, float temperature, const float in[3],
                           float out[3]) {
    float u[3][3], offset[3], bank[GRADE_LOOK_FLOATS];
    identity_bank(bank);
    grade_correction(saturation, contrast, brightness, temperature, u, offset);
    grade_apply(bank, u, offset);
    bank_rgb(bank, in, out);
}

/* The neutral values: the check is true only for (1, 1, 1, 0), U is the identity, u is 0 and a bank stays unchanged. */
static void test_neutral(void) {
    assert(grade_is_neutral(1.0f, 1.0f, 1.0f, 0.0f) == 1);
    assert(grade_is_neutral(0.0f, 1.0f, 1.0f, 0.0f) == 0);
    assert(grade_is_neutral(1.0f, 0.5f, 1.0f, 0.0f) == 0);
    assert(grade_is_neutral(1.0f, 1.0f, 2.0f, 0.0f) == 0);
    assert(grade_is_neutral(1.0f, 1.0f, 1.0f, -1.0f) == 0);
    float u[3][3], offset[3], bank[GRADE_LOOK_FLOATS], copy[GRADE_LOOK_FLOATS];
    grade_correction(1.0f, 1.0f, 1.0f, 0.0f, u, offset);
    for (int i = 0; i < 3; ++i) {
        assert(offset[i] == 0.0f);
        for (int j = 0; j < 3; ++j) assert(u[i][j] == (i == j ? 1.0f : 0.0f));
    }
    const float values[GRADE_LOOK_FLOATS] = {0.8f, 0.1f, 0.05f, 0.0f, 0.2f, 0.7f, 0.1f, 0.0f,
                                             0.1f, 0.2f, 0.65f, 0.0f, 0.03f, -0.02f, 0.01f, 1.0f};
    memcpy(bank, values, sizeof bank);
    memcpy(copy, values, sizeof copy);
    grade_apply(bank, u, offset);
    for (unsigned k = 0; k < GRADE_LOOK_FLOATS; ++k) assert(bank[k] == copy[k]);
}

/* Saturation 0 turns pure red into its luma, and any saturation keeps a grey input grey. */
static void test_saturation(void) {
    float out[3];
    const float red[3] = {1.0f, 0.0f, 0.0f};
    const float grey[3] = {0.42f, 0.42f, 0.42f};
    const float levels[3] = {0.0f, 0.5f, 2.0f};
    apply_settings(0.0f, 1.0f, 1.0f, 0.0f, red, out);
    for (int i = 0; i < 3; ++i) near(out[i], 0.2126f);
    for (int k = 0; k < 3; ++k) {
        apply_settings(levels[k], 1.0f, 1.0f, 0.0f, grey, out);
        for (int i = 0; i < 3; ++i) near(out[i], 0.42f);
    }
}

/* The pivot grey stays at the pivot for c = 0.5 and 1.5, and a grey of 0.28 goes to 0.18 + c * 0.1. */
static void test_contrast(void) {
    float out[3];
    const float pivot[3] = {0.18f, 0.18f, 0.18f};
    const float grey[3] = {0.28f, 0.28f, 0.28f};
    const float levels[2] = {0.5f, 1.5f};
    for (int k = 0; k < 2; ++k) {
        apply_settings(1.0f, levels[k], 1.0f, 0.0f, pivot, out);
        for (int i = 0; i < 3; ++i) near(out[i], 0.18f);
        apply_settings(1.0f, levels[k], 1.0f, 0.0f, grey, out);
        for (int i = 0; i < 3; ++i) near(out[i], 0.18f + levels[k] * 0.1f);
    }
}

/* Brightness 2 doubles a grey input. */
static void test_brightness(void) {
    float out[3];
    const float grey[3] = {0.3f, 0.3f, 0.3f};
    apply_settings(1.0f, 1.0f, 2.0f, 0.0f, grey, out);
    for (int i = 0; i < 3; ++i) near(out[i], 0.6f);
}

/* For t = 1 and t = -1 the luma of the corrected white is 1, and t = 1 lifts the red gain over the blue (t = -1 the
   reverse). */
static void test_temperature(void) {
    const float white[3] = {1.0f, 1.0f, 1.0f};
    const float levels[2] = {1.0f, -1.0f};
    for (int k = 0; k < 2; ++k) {
        float out[3], u[3][3], offset[3];
        apply_settings(1.0f, 1.0f, 1.0f, levels[k], white, out);
        const float luma = 0.2126f * out[0] + 0.7152f * out[1] + 0.0722f * out[2];
        near(luma, 1.0f);
        grade_correction(1.0f, 1.0f, 1.0f, levels[k], u, offset);
        if (levels[k] > 0.0f)
            assert(u[0][0] > u[2][2]);
        else
            assert(u[0][0] < u[2][2]);
    }
}

/* A made-up game matrix and offset: the corrected bank applied to an input equals U * (G * input + g) + u, and
   +0x3C stays 1. */
static void test_combine(void) {
    const float game[3][3] = {{0.8f, 0.1f, 0.1f}, {0.2f, 0.7f, 0.1f}, {0.1f, 0.2f, 0.7f}};
    const float shift[3] = {0.05f, -0.02f, 0.01f};
    const float in[3] = {0.3f, 0.6f, 0.9f};
    float bank[GRADE_LOOK_FLOATS], u[3][3], offset[3], got[3], base[3], want[3];
    memset(bank, 0, sizeof bank);
    for (int i = 0; i < 3; ++i) {
        bank[GRADE_MATRIX_FLOATS + i] = shift[i];
        for (int j = 0; j < 3; ++j) bank[4 * j + i] = game[i][j];
    }
    bank[15] = 1.0f;
    grade_correction(0.7f, 1.2f, 1.1f, 0.3f, u, offset);
    grade_apply(bank, u, offset);
    assert(bank[15] == 1.0f);
    bank_rgb(bank, in, got);
    for (int i = 0; i < 3; ++i) {
        base[i] = shift[i];
        for (int j = 0; j < 3; ++j) base[i] += game[i][j] * in[j];
    }
    for (int i = 0; i < 3; ++i) {
        want[i] = offset[i];
        for (int k = 0; k < 3; ++k) want[i] += u[i][k] * base[k];
    }
    for (int i = 0; i < 3; ++i) near(got[i], want[i]);
}

/* The layout: a bank where only the float at +0x10 * 1 + 4 * 0 is 1 maps input (0, 1, 0) to output R = 1. */
static void test_layout(void) {
    float bank[GRADE_LOOK_FLOATS], u[3][3], offset[3], out[3];
    const float in[3] = {0.0f, 1.0f, 0.0f};
    memset(bank, 0, sizeof bank);
    bank[4] = 1.0f;
    bank[15] = 1.0f;
    grade_correction(1.0f, 1.0f, 1.0f, 0.0f, u, offset);
    grade_apply(bank, u, offset);
    bank_rgb(bank, in, out);
    near(out[0], 1.0f);
    near(out[1], 0.0f);
    near(out[2], 0.0f);
}

/* A value outside a setting's range gives the same U and u as that range's limit: saturation 5 as 2, contrast 0.1 as
   0.5, brightness 9 as 2 and temperature -3 as -1, the other settings at their neutral values. The limits are the
   ranges of grade_math.h, not the output of the code. */
static void test_clamp(void) {
    const float outside[4] = {5.0f, 0.1f, 9.0f, -3.0f};
    const float limit[4] = {GRADE_SATURATION_MAX, GRADE_CONTRAST_MIN, GRADE_BRIGHTNESS_MAX, GRADE_TEMPERATURE_MIN};
    for (int k = 0; k < 4; ++k) {
        float raw[4] = {GRADE_SATURATION_NEUTRAL, GRADE_CONTRAST_NEUTRAL, GRADE_BRIGHTNESS_NEUTRAL,
                        GRADE_TEMPERATURE_NEUTRAL};
        float clamped[4];
        memcpy(clamped, raw, sizeof raw);
        raw[k] = outside[k];
        clamped[k] = limit[k];
        float u_out[3][3], o_out[3], u_lim[3][3], o_lim[3];
        grade_correction(raw[0], raw[1], raw[2], raw[3], u_out, o_out);
        grade_correction(clamped[0], clamped[1], clamped[2], clamped[3], u_lim, o_lim);
        for (int i = 0; i < 3; ++i) {
            near(o_out[i], o_lim[i]);
            for (int j = 0; j < 3; ++j) near(u_out[i][j], u_lim[i][j]);
        }
    }
}

int main(void) {
    test_neutral();
    test_saturation();
    test_contrast();
    test_brightness();
    test_temperature();
    test_combine();
    test_layout();
    test_clamp();
    puts("grade_math: ok");
    return 0;
}
