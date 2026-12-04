// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 the NXAevora contributors
// The AO on the lit scene colour: the value is raised to the strength's power and multiplied into the target by the
// blend (source factor ZERO, destination factor SRC_COLOR), so this pass never reads the colour. At half size the
// four nearest AO texels are weighted by how close their view depth is to this pixel's.
#version 450
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 o_ao;
layout(set = 0, binding = 0) uniform sampler2D u_ao;       // the denoised AO, red
layout(set = 0, binding = 1) uniform sampler2D u_depth;    // the scene's depth
layout(set = 0, binding = 2) uniform sampler2D u_ao_depth; // the prefilter's mip 0: the AO texel's view depth
// The lit draw's fog constants, captured from its fragment banks: the factor k fades the AO in the distance fc.
layout(set = 0, binding = 3) uniform Fog {
    vec4 c;        // bank 3 element 63: rgb fog colour, a fog alpha
    vec4 e64;      // bank 3 element 64: x, y distance ramp; z, w height ramp
    vec4 e19;      // bank 4 element 19: xyz reference point
    mat4 m;        // bank 4 elements 12-15: the four columns of M
    vec4 viewport; // scene viewport x, y, width, height (height may be negative)
    vec4 b1;       // x: small floor of both normalisers; y: 1 when the factor is known
} fc;
layout(push_constant) uniform A {
    vec4 depth;    // DepthUnpackConsts x and y, the strength's power, 1 at half size
    vec4 size;     // AO width, AO height, scene width, scene height
    vec4 viewport; // x, y: the AO area's origin in scene pixels
    vec4 area;     // the AO area's x, y, width, height in AO pixels
} pc;

float view_depth(float stored) { return pc.depth.x / (pc.depth.y - stored); }

float nearest_ao(ivec2 base, float z) {
    vec2 ao_size = pc.size.xy;
    ivec2 limit = ivec2(ao_size) - ivec2(1);
    float sum = 0.0;
    float sum_weight = 0.0;
    for (int j = 0; j < 2; ++j)
        for (int i = 0; i < 2; ++i) {
            ivec2 tap = clamp(base + ivec2(i, j), ivec2(0), limit);
            float ao_value = texelFetch(u_ao, tap, 0).r;
            float tap_depth = texelFetch(u_ao_depth, tap, 0).r;
            float weight = 1.0 / (1e-3 + abs(tap_depth - z) / z);
            sum += ao_value * weight;
            sum_weight += weight;
        }
    return sum_weight > 0.0 ? sum / sum_weight : 1.0;
}

void main() {
    ivec2 pix = ivec2(gl_FragCoord.xy);
    float stored = texelFetch(u_depth, pix, 0).r;
    // The far plane (stored depth 0, no geometry) is not darkened.
    if (!(stored > 0.0)) {
        o_ao = vec4(1.0);
        return;
    }
    // Scene pixel q is AO pixel (q - origin) / (half ? 2 : 1).
    ivec2 ao_pix = (pix - ivec2(pc.viewport.xy)) / (pc.depth.w > 0.5 ? 2 : 1);
    float z = view_depth(stored);
    float ao = pc.depth.w > 0.5 ? nearest_ao(ao_pix, z) : texelFetch(u_ao, ao_pix, 0).r;
    // The lit draw's fog factor k: the two ramps of D and H, their sum clamped, times the fog alpha. A missing or
    // short constant bank leaves b1.y at 0, so the fade is off and the AO keeps its value.
    float k = 0.0;
    if (fc.b1.y > 0.5) {
        vec2 ndc = 2.0 * (gl_FragCoord.xy - fc.viewport.xy) / fc.viewport.zw - 1.0;
        vec4 p = fc.m * vec4(ndc, stored, 1.0);
        vec3 world = p.xyz / p.w;
        float dist = length(world - fc.e19.xyz);
        float height = abs(world.y - fc.e19.y);
        float denom_d = max(fc.e64.y - fc.e64.x, fc.b1.x);
        float denom_h = max(fc.e64.w - fc.e64.z, fc.b1.x);
        float ramp_d = denom_d > 0.0 ? clamp((dist - fc.e64.x) / denom_d, 0.0, 1.0) : 0.0;
        float ramp_h = denom_h > 0.0 ? clamp((height - fc.e64.z) / denom_h, 0.0, 1.0) : 0.0;
        k = clamp(ramp_d + ramp_h, 0.0, 1.0) * fc.c.a;
    }
    o_ao = vec4(mix(pow(clamp(ao, 0.0, 1.0), pc.depth.z), 1.0, k));
}
