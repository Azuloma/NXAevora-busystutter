// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 the NXAevora contributors
// Copyright (C) 2016-2021, Intel Corporation
// Ported from XeGTAO (MIT), commit a5b1686c7ea37788eeb3576b5be47f7c03db532c,
// Source/Rendering/Shaders/XeGTAO.hlsli: the view-space helpers, the edges and normal, and the depth MIP filter.
// Each including shader declares the push block `pc` (ao_math.h's AoConstants and its two size words) before this file.
#ifndef XEGTAO_COMMON_GLSL
#define XEGTAO_COMMON_GLSL
const float XE_GTAO_PI = 3.14159265358979323846;
const float XE_GTAO_PI_HALF = 1.57079632679489661923;

// XeGTAO is written in HLSL; GLSL 450 has no saturate.
float saturate(float x) { return clamp(x, 0.0, 1.0); }
vec2 saturate(vec2 x) { return clamp(x, vec2(0.0), vec2(1.0)); }
vec4 saturate(vec4 x) { return clamp(x, vec4(0.0), vec4(1.0)); }

// screenDepth: the raw depth the game stored; the result is the view depth (d = -z) that XeGTAO works in.
float xe_screen_to_view_depth(float screen_depth) {
    return pc.DepthUnpackConsts.x / (pc.DepthUnpackConsts.y - screen_depth);
}
vec3 xe_view_position(vec2 screen_pos, float view_depth) {
    return vec3((pc.NDCToViewMul * screen_pos + pc.NDCToViewAdd) * view_depth, view_depth);
}
float xe_clamp_depth(float depth) { return clamp(depth, 0.0, 3.402823466e+38); }

vec4 xe_edges(float center, float left, float right, float top, float bottom) {
    vec4 e = vec4(left, right, top, bottom) - center;
    float slope_lr = (e.y - e.x) * 0.5;
    float slope_tb = (e.w - e.z) * 0.5;
    vec4 adjusted = e + vec4(slope_lr, -slope_lr, slope_tb, -slope_tb);
    e = min(abs(e), abs(adjusted));
    return saturate(vec4(1.25) - e / (center * 0.011));
}
float xe_pack_edges(vec4 e) {
    e = round(saturate(e) * 2.9);
    return dot(e, vec4(64.0 / 255.0, 16.0 / 255.0, 4.0 / 255.0, 1.0 / 255.0));
}
vec4 xe_unpack_edges(float value) {
    uint packed = uint(value * 255.5);
    return saturate(vec4(float((packed >> 6) & 3u), float((packed >> 4) & 3u), float((packed >> 2) & 3u),
                         float(packed & 3u)) / 3.0);
}
vec3 xe_normal(vec4 e, vec3 center, vec3 left, vec3 right, vec3 top, vec3 bottom) {
    vec4 accepted = saturate(vec4(e.x * e.z, e.z * e.y, e.y * e.w, e.w * e.x) + 0.01);
    vec3 n = accepted.x * cross(normalize(left - center), normalize(top - center)) +
             accepted.y * cross(normalize(top - center), normalize(right - center)) +
             accepted.z * cross(normalize(right - center), normalize(bottom - center)) +
             accepted.w * cross(normalize(bottom - center), normalize(left - center));
    return normalize(n);
}
/* The G-buffer 0x2C world normal (lit1:1016-1321): 15.9375 = 255/16 splits G, 4080 = 255*16 and 4096 = 16*256 are the
   two 12-bit ranges, scale is bank 1 element 0. The game keeps z = 1-|x|-|y| across the fold and normalizes. */
vec3 xe_gbuffer_normal(vec3 t, float scale) {
    float g16 = t.g * 15.9375;
    float ghi = floor(g16);
    vec2 d = clamp(vec2(t.r * 4080.0 + ghi, (g16 - ghi) * 4096.0 + t.b * 255.0) * scale - 1.0, -1.0, 1.0);
    float z = 1.0 - abs(d.x) - abs(d.y);
    if (z < 0.0) d = vec2((d.x < 0.0 ? -1.0 : 1.0) * (1.0 - abs(d.y)),
                          (d.y < 0.0 ? -1.0 : 1.0) * (1.0 - abs(d.x)));
    return normalize(vec3(d, z));
}
// The depth-guided weight of one 3x3 normal tap: 1 at the same depth, 0 beyond 2% of the center depth.
const float XE_GTAO_NORMAL_BLUR_DEPTH = 0.02;
float xe_normal_blur_weight(float z_center, float z_neighbor) {
    if (!(z_center > 0.0)) return 0.0;
    return saturate(1.0 - abs(z_center - z_neighbor) / (XE_GTAO_NORMAL_BLUR_DEPTH * z_center));
}
float xe_fast_sqrt(float x) { return uintBitsToFloat(0x1fbd1df5u + (floatBitsToInt(x) >> 1)); }
float xe_fast_acos(float x) {
    float a = abs(x);
    float res = -0.156583 * a + XE_GTAO_PI_HALF;
    res *= xe_fast_sqrt(1.0 - a);
    return x >= 0.0 ? res : XE_GTAO_PI - res;
}

// The weighted average of 4 depths of one level for the next: XeGTAO_DepthMIPFilter.
float xe_depth_mip_filter(float d0, float d1, float d2, float d3) {
    float max_depth = max(max(d0, d1), max(d2, d3));
    float radius = 0.75 * pc.EffectRadius * pc.RadiusMultiplier;
    float falloff = pc.EffectFalloffRange * radius;
    float from = radius * (1.0 - pc.EffectFalloffRange);
    float mul = -1.0 / falloff;
    float add = from / falloff + 1.0;
    float w0 = saturate((max_depth - d0) * mul + add);
    float w1 = saturate((max_depth - d1) * mul + add);
    float w2 = saturate((max_depth - d2) * mul + add);
    float w3 = saturate((max_depth - d3) * mul + add);
    float sum = w0 + w1 + w2 + w3;
    return sum > 0.0 ? (w0 * d0 + w1 * d1 + w2 * d2 + w3 * d3) / sum : max_depth;
}
#endif
