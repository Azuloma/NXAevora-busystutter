<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
<!-- Copyright 2026 the NXAevora contributors -->

# Colour grading

## Purpose

The colour grade changes the colours of the picture with four settings. Saturation sets how strong the colours are. Contrast sets how far apart the light and the dark parts are. Brightness sets how bright the picture is. Colour temperature sets the balance between cool and warm colours. The four settings are on the Visuals page of the engine menu.

The grade works on the game's own colour matrix. It changes a host copy of that matrix, so it adds no pass and costs no GPU time. The grade works with every anti-aliasing mode. The changes are listed in [runtime-changes.md](../../build/runtime-changes.md).

With all four settings at their neutral values, the host makes no copy, and the game's own colours reach the GPU unchanged.

## Settings

The settings are in the section Visuals of `engine/src/nx/runtime/settings.txt`. The grade reads them each time the composite draws. The menu shows the rows as Saturation, Contrast, Brightness and Color temperature.

| Setting | Values | Default | Effect |
| --- | --- | --- | --- |
| `grade_saturation` | `0.0` to `2.0` | `1.2` | How strong the colours are. `0` gives no colour, and `2` gives the strongest colours. |
| `grade_contrast` | `0.5` to `1.5` | `1.25` | How far apart the light and the dark parts are. `0.5` gives a flat picture, and `1.5` gives the strongest contrast. |
| `grade_brightness` | `0.5` to `2.0` | `0.9` | How bright the picture is. `0.5` is darker, and `2.0` is brighter. |
| `grade_temperature` | `-1.0` to `1.0` | `0.3` | The colour balance. `-1` is cooler, with more blue. `1` is warmer, with more red. |

The grade is on by default, with the values in the table. The neutral values are 1 for the first three settings and 0 for the colour temperature. At the neutral values, the game's own colours are kept. The correction clamps each setting to its range before it uses the value.

The Visuals page also holds the ambient occlusion rows and the foliage light rows. They moved there from the Graphics page.

## The game's look matrix

The game's final composite pass applies a 3 by 3 colour matrix and an offset to the scene colour. The pass runs in linear RGB, after the tone step and before the conversion to sRGB. The game reads the matrix and the offset from a constant buffer of the pass.

The grade does not change the game's memory. When at least one setting is away from its neutral value, the host takes a copy of the buffer, corrects the matrix and the offset in the copy, and gives the copy to the GPU. The other words of the buffer stay as the game wrote them.

The host refuses the copy in some cases. It refuses when the buffer has no address, when the buffer is too small or too large, when a read is larger than the buffer, or when no room is left for the copy. It also refuses when a matrix or offset value of the game, or of the corrected copy, is not finite. A refused call gives the GPU the game's own buffer. The log gets one line that begins `arceus-grade:` the first time each reason occurs.

## The correction

The correction builds a 3 by 3 matrix U and an offset vector u from the four settings. It works on linear RGB values.

- Brightness is a gain. It multiplies both U and u.
- Contrast turns the colours around a linear mid grey of 0.18. The offset u holds the mid grey times one minus the contrast, so a grey of 0.18 stays at 0.18 when the contrast changes.
- Saturation mixes each channel with the Rec. 709 luma of the colour, which uses the weights 0.2126 for red, 0.7152 for green and 0.0722 for blue. At 0 each channel becomes the luma. At 1 the colour does not change.
- Colour temperature scales red up by `0.1` times the setting and blue down by the same amount, or the reverse for a negative setting. It then divides the three gains by their luma, so the luma of white stays 1.

The combined correction is:

```
U = brightness * contrast * saturation matrix * temperature gains
u = brightness * 0.18 * (1 - contrast) for each channel
```

The game's matrix G and offset g become U times G, and U times g plus u.

## Limits and open points

- The rules are checked on the host only. The host test `grade_math` in `engine/tests/grade_math.c` covers the neutral values, the clamp of the ranges, each setting, the combined matrix and the layout of the look block. No shader is part of the grade. The hook in the renderer (`gpu/vk/render.c`) has no host test.
- The user ran the game for about 17 minutes with the default values: saturation 1.2, contrast 1.25, brightness 0.9 and temperature 0.3. The user saw no problem, and the log had no line that begins `arceus-grade:`. The picture at other values is not checked.

## Current state

- The grade is on by default, with the values in [Settings](#settings).
- The Visuals page is on the engine menu between Display and Graphics.
