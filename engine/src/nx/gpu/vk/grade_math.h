/* SPDX-License-Identifier: GPL-3.0-or-later
   Copyright 2026 the NXAevora contributors */
/* The colour grade of the game's own look matrix without the renderer: the four settings and their ranges, the
   linear RGB correction U and u, and the change of the look bank's 12 matrix floats. Pure C, no Vulkan, no global and
   no allocation; a setting is clamped before use and the fourth offset word stays as it is. */
#ifndef SNX_VK_GRADE_MATH_H
#define SNX_VK_GRADE_MATH_H
#include <math.h>
#include <stdint.h>

/* The Rec. 709 luma weights of the saturation's grey and of the temperature's luma. */
#define GRADE_LUMA_R 0.2126f
#define GRADE_LUMA_G 0.7152f
#define GRADE_LUMA_B 0.0722f
/* The linear mid grey of the contrast and the temperature gain at 1. */
#define GRADE_PIVOT 0.18f
#define GRADE_TEMPERATURE_GAIN 0.1f
/* The neutral values and the ranges of the four settings. */
#define GRADE_SATURATION_NEUTRAL 1.0f
#define GRADE_CONTRAST_NEUTRAL 1.0f
#define GRADE_BRIGHTNESS_NEUTRAL 1.0f
#define GRADE_TEMPERATURE_NEUTRAL 0.0f
#define GRADE_SATURATION_MIN 0.0f
#define GRADE_SATURATION_MAX 2.0f
#define GRADE_CONTRAST_MIN 0.5f
#define GRADE_CONTRAST_MAX 1.5f
#define GRADE_BRIGHTNESS_MIN 0.5f
#define GRADE_BRIGHTNESS_MAX 2.0f
#define GRADE_TEMPERATURE_MIN (-1.0f)
#define GRADE_TEMPERATURE_MAX 1.0f
/* The look bank: 16 floats, the matrix in the first 12 and the offset in the last 4, and the largest bank a copy
   holds. */
#define GRADE_LOOK_FLOATS 16u
#define GRADE_MATRIX_FLOATS 12u
#define GRADE_OFFSET_FLOATS 4u
#define GRADE_LOOK_BYTES 64u
#define GRADE_BANK_LIMIT 0x1000u

/* The value inside the range. */
static inline float grade_clamp(float value, float low, float high) {
    if (value < low) return low;
    if (value > high) return high;
    return value;
}

/* 1 when all four settings are their neutral values, when the game's own bytes go to the GPU unchanged. */
static inline int grade_is_neutral(float saturation, float contrast, float brightness, float temperature) {
    return saturation == GRADE_SATURATION_NEUTRAL && contrast == GRADE_CONTRAST_NEUTRAL &&
           brightness == GRADE_BRIGHTNESS_NEUTRAL && temperature == GRADE_TEMPERATURE_NEUTRAL;
}

/* The correction U = b * c * S * T and u = b * p * (1 - c) * (1, 1, 1), from the four clamped settings. Each row of
   S is the luma weights at 0 saturation, T is the diagonal of the luma-normalised temperature gains, and the luma of
   white stays 1. */
static inline void grade_correction(float saturation, float contrast, float brightness, float temperature,
                                    float u[3][3], float offset[3]) {
    const float s = grade_clamp(saturation, GRADE_SATURATION_MIN, GRADE_SATURATION_MAX);
    const float c = grade_clamp(contrast, GRADE_CONTRAST_MIN, GRADE_CONTRAST_MAX);
    const float b = grade_clamp(brightness, GRADE_BRIGHTNESS_MIN, GRADE_BRIGHTNESS_MAX);
    const float t = grade_clamp(temperature, GRADE_TEMPERATURE_MIN, GRADE_TEMPERATURE_MAX);
    float gain[3];
    gain[0] = 1.0f + GRADE_TEMPERATURE_GAIN * t;
    gain[1] = 1.0f;
    gain[2] = 1.0f - GRADE_TEMPERATURE_GAIN * t;
    const float luma = GRADE_LUMA_R * gain[0] + GRADE_LUMA_G * gain[1] + GRADE_LUMA_B * gain[2];
    /* the clamped t keeps the luma within about 0.986..1.014, so the divisor cannot be zero */
    const float norm = 1.0f / luma;
    for (int j = 0; j < 3; ++j) gain[j] *= norm;
    const float level = b * GRADE_PIVOT * (1.0f - c);
    for (int i = 0; i < 3; ++i) {
        offset[i] = level;
        for (int j = 0; j < 3; ++j) {
            const float grey = (1.0f - s) * (j == 0 ? GRADE_LUMA_R : j == 1 ? GRADE_LUMA_G : GRADE_LUMA_B);
            const float diagonal = j == i ? s : 0.0f;
            u[i][j] = b * c * (grey + diagonal) * gain[j];
        }
    }
}

/* The look bank's 12 matrix floats and 3 offset floats changed in place by U and u; +0x3C stays as it is. The float
   at +0x10 * j + 4 * i is the weight of input channel j on output channel i, and the offset of output channel i is
   at +0x30 + 4 * i. */
static inline void grade_apply(float look[GRADE_LOOK_FLOATS], const float u[3][3], const float offset[3]) {
    float game[3][3];
    float shift[3];
    for (int i = 0; i < 3; ++i) {
        shift[i] = look[GRADE_MATRIX_FLOATS + i];
        for (int j = 0; j < 3; ++j) game[i][j] = look[4 * j + i];
    }
    for (int i = 0; i < 3; ++i) {
        float moved = 0.0f;
        for (int k = 0; k < 3; ++k) moved += u[i][k] * shift[k];
        look[GRADE_MATRIX_FLOATS + i] = moved + offset[i];
        for (int j = 0; j < 3; ++j) {
            float sum = 0.0f;
            for (int k = 0; k < 3; ++k) sum += u[i][k] * game[k][j];
            look[4 * j + i] = sum;
        }
    }
}
#endif
