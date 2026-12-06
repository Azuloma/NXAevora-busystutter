<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
<!-- Copyright 2026 the NXAevora contributors -->

# Ambient occlusion

## Purpose

The setting `ambient_occlusion` turns on the ambient occlusion pass of NXAevora Engine in the Vulkan renderer. The pass uses XeGTAO, an ambient occlusion method from Intel. It darkens corners, creases, and places where two surfaces meet. It reads the scene depth and the normal of each surface, and it multiplies its result into the lit scene colour. The pass runs after the game's lit draw, before the effects, the water, and the menus are drawn.

The XeGTAO code is ported from upstream commit `a5b1686c7ea37788eeb3576b5be47f7c03db532c` under the MIT license. The apply pass, the wide blur and the fog fade are NXAevora's. The normal that comes from the game's G-buffer, with its blur, replaces the normal that XeGTAO takes from the depth. The changes are listed in [runtime-changes.md](../../build/runtime-changes.md).

## Settings

The settings are in `engine/src/nx/runtime/settings.txt`. The pass reads them at each frame that it runs.

| Setting | Values | Default | Effect |
| --- | --- | --- | --- |
| `ambient_occlusion` | `0` Off, `1` XeGTAO | `0` | Off runs no pass. XeGTAO runs the passes described below. |
| `ao_quality` | `0` Low to `3` Ultra | `2` (High) | The number of slices and steps that each pixel samples. Low uses 1 slice of 2 steps, Medium uses 2 slices of 2 steps, High uses 3 slices of 3 steps, and Ultra uses 9 slices of 3 steps. |
| `ao_resolution` | `0` Full, `1` Half | `0` (Full) | The size of the AO image. Half takes about a quarter of the work, but it is less exact at thin objects such as grass. |
| `ao_strength` | `0.0` to `1.0` | `0.40` | How dark the occlusion is. A strength of `0` runs no pass. |
| `ao_radius` | `0.1` to `10.0` | `5.0` | The distance over which the occlusion reaches, in the game's world units. |
| `ao_debug_view` | `0` Off, `1` AO mask | `0` (Off) | Shows the AO value as grey in place of the scene. White means no occlusion. The effects, the water, and the menus are still drawn over it, and the strength still applies. |

## The frame and the passes

The hook decides when a frame has AO. It finds the frame's G-buffer draw, which writes the depth. Then it finds the lit draw, which writes the lit scene colour with that same depth. The passes run at the first later draw that uses the same lit colour and depth. This happens once in each frame. A frame without this sequence has no AO, and each cause of a skipped frame is logged once.

The passes run in this order.

1. The depth prefilter (`shaders/xegtao_prefilter.comp`) turns the scene depth into view depth. It writes five mip levels (`AO_DEPTH_MIPS`).
2. The main pass (`shaders/xegtao_main.comp`) samples the horizons of each pixel with the slices and steps of the quality setting. It writes the AO term and the edges. It takes the normal as described in [The G-buffer normal and the blur](#the-g-buffer-normal-and-the-blur). The AO image has one 8 bit channel, so the main pass stores the term 1.5 times smaller (`AO_OCCLUSION_TERM_SCALE`), and the denoise pass restores it.
3. The denoise pass (`shaders/xegtao_denoise.comp`) blurs the AO in `AO_DENOISE_PASSES` (3) passes, which alternate between two AO images. Each pass weights each neighbour by the edges, so the blur does not cross an edge. The passes before the last one blur with a fifth of the blur beta (`AO_DENOISE_BLUR_BETA`). The last pass uses the full beta, and it multiplies the term back by the occlusion term scale. The host writes the beta of each pass into the push constants. The helpers `ao_denoise_final` and `ao_denoise_beta` in `ao_math.h` give the last-pass flag and the beta of the pass.
4. The wide blur (`shaders/ao_blur.comp`) blurs the denoised AO once more. It runs in two passes. The first is horizontal, and it writes the first AO image. The second is vertical, and it writes the denoised AO image. The blur is a separable Gaussian of 7 taps. `AO_BLUR_RADIUS` (3) taps lie on each side of the centre, and `AO_BLUR_SIGMA` (2.0) is the Gaussian sigma in taps. The spatial weight of a tap at distance `i` is `exp(-i*i / (2 * sigma * sigma))`, as `ao_blur_spatial` in `ao_math.h` computes it. The blur reads the view depth from mip 0 of the depth prefilter, and it weights each tap by its depth, so the blur does not cross a depth edge. The depth weight of the centre is 1. For another tap, the weight falls linearly to 0 at a depth difference of `AO_BLUR_DEPTH_REL` (0.02) times the centre depth and times the distance of the tap in taps (`ao_blur_depth`). A tap whose depth gives no positive divisor, or a NaN, gets the weight 0.
5. The apply pass (`shaders/ao_apply.frag`) reads the blurred AO. It reads the view depth of each AO texel from mip 0 of the depth prefilter, and it raises the AO value to a power and multiplies it into the lit scene colour. The power is `AO_FINAL_POWER` (2.2) times `ao_strength`. At the default strength of 0.40, the power is 0.88. The pass uses a blend that multiplies into the target, so it does not read the scene colour. Pixels with no geometry, which have a stored depth of 0, are not darkened. The fog fade of the next section is applied here too.

The AO has no history, so a moving object leaves no trail.

The noise index stays fixed (`AO_NOISE_INDEX`, 0) in every anti-aliasing mode. The AO has no history, and the TAA variance clip drops a noise that changes each frame. So a moving noise index gives a moving grain. The 3 denoise passes and the wide blur remove the fixed grain together. The denoise passes stay at 3 (`AO_DENOISE_PASSES`).

With a temporal resolve (TAA or a temporal upscaler, seen as a non-zero frame jitter), the scene depth is drawn with the jitter. The main pass moves its view reconstruction by the same jitter. The jitter is scaled from the viewport to the AO source size (`ao_jitter_source` in `ao_math.h`).

The passes do not change the game's state. The game's next draw sets its state again.

The shaders are in `engine/src/nx/gpu/vk/shaders/`. The build compiles them to SPIR-V in the header `engine/src/nx/gpu/vk/ao_spv.h`. The XeGTAO defaults of the commit are named in `engine/src/nx/gpu/vk/ao_math.h`. Among them, `AO_FALLOFF_RANGE` is 0.615, `AO_RADIUS_MULTIPLIER` is 1.457, `AO_SAMPLE_DISTRIBUTION_POWER` is 2.0, `AO_DEPTH_MIP_OFFSET` is 3.3, and `AO_DENOISE_BLUR_BETA` is 1.2.

## The objects and their lifetime

The pass keeps its pipelines, its set layouts, its pipeline layouts and its sampler between frames. When the setting goes off, the hook releases them at the next present. The renderer releases them also at its state reset. The release goes through the deferred destroy, which runs after the frames in flight, so that no recorded frame still uses them. The next enable makes them again.

When there is no memory for the deferred hold, the objects stay, and the next call tries again. A pipeline that has no memory for its own hold is leaked rather than destroyed, because a frame in flight may still use it.

## The fog fade

The game's lit draws apply their own fog. If the AO were not faded with that fog, the fog would be darkened twice. The apply pass therefore computes the fog factor `k` of each pixel, with the same formula as the lit draw, and it mixes the AO towards 1 with `k`. Where `k` is 1, the AO is gone. Where `k` is 0, the AO is at full strength.

```
P = (M * vec4(ndc, depth, 1)).xyz / w     world position of the pixel, M is the inverse view-projection
D = length(P - e19.xyz)                   distance from the reference point
H = abs(P.y - e19.y)                      height above the reference point
rampD = saturate((D - e64.x) / max(e64.y - e64.x, floor))
rampH = saturate((H - e64.z) / max(e64.w - e64.z, floor))
k = saturate(rampD + rampH) * C.a
output = mix(pow(ao, power), 1, k)
```

The constants come from the lit draw. `C` is bank 3 element 63, and `e64` is bank 3 element 64. `e19` is bank 4 element 19, and `M` is bank 4 elements 12 to 15. `floor` is the x component of bank 1 element 2. The host copies these values at the lit draw. If a bank is missing or too short, the fade is off, the AO keeps its value, and one log line says so. The `ndc` value is the pixel's position in the scene viewport, from -1 to 1.

## The G-buffer normal and the blur

The lit draws use the normal of each surface for their own lighting. The game writes this normal to a G-buffer surface, which the lit draw binds at slot word `0x2C`. The pass takes the normal from that surface, so the AO follows the same normal as the lighting. The surface holds an octahedral normal in world space, packed as two 12 bit values. The red channel holds the upper 8 bits of the first value. The upper nibble of green holds its lower 4 bits. The lower nibble of green holds the upper 4 bits of the second value, and the blue channel holds its lower 8 bits. The decode, `ao_normal_decode` in `ao_math.h`, multiplies each value by the scale in bank 1 element 0 (x component) and subtracts 1. The third axis is `1 - |x| - |y|`, and the coordinates fold when that axis is negative, as the game does.

The host captures the normal at the first lit draw in a frame that binds this surface. It does not use the first lit draw of the frame. The world-to-view matrix is `V = VP * inverse(P)`, with `VP` at bank 4 offset `+0x00` and `P` at offset `+0x80`. The view normal is `V` times the world normal, and its z is then negated. The game's view z is negative in front of the camera, and XeGTAO works with positive depth.

The main pass then averages each normal with its 3 x 3 neighbours. A neighbour has weight 1 at the same view depth. Its weight falls to 0 at a depth difference of 2 percent of the centre depth (`AO_NORMAL_BLUR_DEPTH`). In the field, the G-buffer normal with this blur removed the facets on low-poly models. If no lit draw of a frame binds the surface, the main pass keeps the normal from the depth. The log names the reason once.

## Limits and open points

- The fog formula uses bank 4 element 19 as its reference point, as the game does. It is not proven that this point is the camera position.
- A ramp with no span and a floor of 0 stays at 0. The game's result for that case is not known.
- On some draws, the game's lit shader skips its fog mix when a bit test on bank 3 element 121 holds. The AO fade does not test that bit, so the fade can apply on such a draw. The meaning of the bit is not known, and whether this shows in a run is not checked.
- The sign of the view normal comes from reading the code. In the field, the AO was on the correct side, but no test checks the sign.
- The host test `ao_math` in `engine/tests/ao_math.c` covers the constants, the jitter of the frame, the quality table, the fog factor, the normal decode, the view matrix, the normal blur, the noise, and the wide blur weights (`test_blur_spatial` and `test_blur_depth`, which cover a negative tap, a zero, negative or sky depth, and NaN). The shaders and the GPU passes have no host test.

## Current state

- The pass is on only when `ambient_occlusion` is `1`. The default is `0`, which is off.
- In a run of the game, the facets of the normal were gone, the AO was on the correct side, and the fog was not changed.
- In user runs on 2026-12-06 in Jubilife Village, with SMAA and with TAA, the grain of the AO was much reduced.
