// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 the NXAevora contributors
// The pure rules of the debug overlays (debug_overlays_layout.h).

#include "nx/gpu/vk/debug_overlays_layout.h"

#include <cstdio>
#include <cstring>

extern "C" {
#include "nx/runtime/platform/hud.h"
}

namespace debug_overlay {
namespace {

constexpr double kBytesPerGigabyte = 1024.0 * 1024.0 * 1024.0;
constexpr int kEllipsizeTextMax = 256;
const char kMiddleDot[] = "\xC2\xB7";
const char kEllipsis[] = "...";
const char* const kUnknownValue = "\xE2\x80\x94"; // em dash

// The bytes of the UTF-8 character at s: 1 for an ASCII byte, up to 4 for a
// lead byte, and 1 for a byte that is not a lead byte.
size_t Utf8CharBytes(const char* s) {
    const unsigned char c = static_cast<unsigned char>(*s);
    if ((c & 0x80u) == 0u) return 1;
    if ((c & 0xE0u) == 0xC0u) return 2;
    if ((c & 0xF0u) == 0xE0u) return 3;
    if ((c & 0xF8u) == 0xF0u) return 4;
    return 1;
}

bool IsTop(int corner) { return corner == kCornerTopLeft || corner == kCornerTopRight; }

bool IsLeft(int corner) { return corner == kCornerTopLeft || corner == kCornerBottomLeft; }

bool OverlapX(const OverlayRect& a, const OverlayRect& b) { return a.x < b.x + b.w && b.x < a.x + a.w; }

// Appends text to out, cut to its room, and returns the appended length.
size_t AppendText(char* out, size_t size, const char* text) {
    const size_t used = std::strlen(out);
    if (used + 1 >= size) return 0;
    const size_t room = size - used - 1;
    size_t length = std::strlen(text);
    if (length > room) length = room;
    std::memcpy(out + used, text, length);
    out[used + length] = '\0';
    return length;
}

} // namespace

int PerfRowCount(int level, int upscaler_row) {
    switch (level) {
    case kLevelMinimal:
        return 1;
    case kLevelStandard:
        return 3;
    case kLevelDetailed:
        return 17 + (upscaler_row ? 1 : 0);
    default:
        return 0;
    }
}

const char* UpscalerName(int upscaler) {
    switch (upscaler) {
    case kFrameUpscalerDlss:
        return "DLSS";
    case kFrameUpscalerFsr:
        return "FSR";
    case kFrameUpscalerXess:
        return "XeSS";
    case kFrameUpscalerSpatial:
        return "Spatial";
    default:
        return nullptr;
    }
}

const char* UpscalingQualityName(int quality) {
    switch (quality) {
    case kFrameQualityNative:
        return "Native";
    case kFrameQualityQuality:
        return "Quality";
    case kFrameQualityBalanced:
        return "Balanced";
    case kFrameQualityPerformance:
        return "Performance";
    case kFrameQualityUltraPerformance:
        return "Ultra Performance";
    default:
        return nullptr;
    }
}

int UpscalerRowShown(int upscaler) { return UpscalerName(upscaler) != nullptr; }

void FormatRenderValue(char* out, size_t size, int upscaler, int quality, int in_w, int in_h, int out_w, int out_h) {
    if (out == nullptr || size == 0) return;
    if (UpscalerRowShown(upscaler) && quality != kFrameQualityNative && in_w > 0 && in_h > 0 && out_w > 0 &&
        out_h > 0 && (in_w != out_w || in_h != out_h)) {
        std::snprintf(out, size, "%dx%d -> %dx%d", in_w, in_h, out_w, out_h);
    } else if (out_w > 0 && out_h > 0) {
        std::snprintf(out, size, "%d x %d", out_w, out_h);
    } else {
        std::snprintf(out, size, "%s", kUnknownValue);
    }
}

void FormatUpscalerValue(char* out, size_t size, int upscaler, int quality) {
    if (out == nullptr || size == 0) return;
    out[0] = '\0';
    const char* name = UpscalerName(upscaler);
    if (name == nullptr) return;
    const char* quality_name = UpscalingQualityName(quality);
    if (quality_name == nullptr)
        std::snprintf(out, size, "%s", name);
    else
        std::snprintf(out, size, "%s %s %s", name, kMiddleDot, quality_name);
}

void FormatRamGigabytes(char* out, size_t size, unsigned long long bytes) {
    if (out == nullptr || size == 0) return;
    if (bytes == 0) {
        std::snprintf(out, size, "%s", kUnknownValue);
        return;
    }
    std::snprintf(out, size, "%.1f GB", static_cast<double>(bytes) / kBytesPerGigabyte);
}

void EllipsizeText(const char* text, float max_width, float (*measure)(const char* text, void* ctx), void* ctx,
                   char* out, size_t size) {
    if (out == nullptr || size == 0) return;
    out[0] = '\0';
    if (text == nullptr) return;
    if (measure == nullptr) {
        std::snprintf(out, size, "%s", text);
        return;
    }
    if (measure(text, ctx) <= max_width) {
        std::snprintf(out, size, "%s", text);
        return;
    }
    const float ellipsis_width = measure(kEllipsis, ctx);
    char prefix[kEllipsizeTextMax];
    size_t length = std::strlen(text);
    if (length >= sizeof prefix) length = sizeof prefix - 1;
    std::memcpy(prefix, text, length);
    prefix[length] = '\0';
    /* when even the ellipsis does not fit, the longest prefix that fits is given with no ellipsis */
    const float extra = ellipsis_width <= max_width ? ellipsis_width : 0.0f;
    size_t cut = 0;
    for (size_t i = 0; prefix[i] != '\0';) {
        const size_t step = Utf8CharBytes(prefix + i);
        const size_t next = i + step <= length ? i + step : length;
        char trial[kEllipsizeTextMax];
        std::memcpy(trial, prefix, next);
        trial[next] = '\0';
        if (measure(trial, ctx) + extra > max_width) break;
        i = next;
        cut = i;
    }
    if (extra > 0.0f)
        std::snprintf(out, size, "%.*s%s", static_cast<int>(cut), prefix, kEllipsis);
    else
        std::snprintf(out, size, "%.*s", static_cast<int>(cut), prefix);
}

int HudWrapText(const char* list, float max_width, float (*measure)(const char* text, void* ctx), void* ctx,
                char* out, size_t size) {
    if (out == nullptr || size == 0) return 0;
    out[0] = '\0';
    if (list == nullptr || list[0] == '\0') return 0;

    AppendText(out, size, HUD_DEBUG_LEAD);
    int lines = 1;
    bool line_has_item = false;
    size_t line_start = 0;

    const char* cursor = list;
    while (*cursor != '\0') {
        const char* end = std::strstr(cursor, ", ");
        const size_t item_length = end != nullptr ? static_cast<size_t>(end - cursor) : std::strlen(cursor);
        char item[128];
        const size_t copy = item_length < sizeof(item) - 1 ? item_length : sizeof(item) - 1;
        std::memcpy(item, cursor, copy);
        item[copy] = '\0';

        const size_t line_end = std::strlen(out);
        if (line_has_item) AppendText(out, size, ", ");
        AppendText(out, size, item);
        const bool too_wide = line_has_item && measure != nullptr && measure(out + line_start, ctx) > max_width;
        if (too_wide) {
            out[line_end] = '\0';
            AppendText(out, size, "\n");
            line_start = std::strlen(out);
            AppendText(out, size, item);
            lines += 1;
        }
        line_has_item = true;
        cursor = end != nullptr ? end + 2 : cursor + item_length;
    }
    return lines;
}

OverlayPlacement PlaceOverlays(const OverlayPlacementInput& in) {
    OverlayPlacement out{};
    const auto x_for = [&](int corner, float width) {
        return IsLeft(corner) ? in.margin : in.screen_w - in.margin - width;
    };

    if (in.hud_shown) {
        out.hud.w = in.hud_w;
        out.hud.h = in.hud_h;
        out.hud.x = (in.screen_w - in.hud_w) * 0.5f;
        if (out.hud.x < in.margin) out.hud.x = in.margin;
        out.hud.y = in.margin;
    }
    const float hud_bottom = out.hud.y + out.hud.h + in.gap;

    const bool same_corner = in.perf_shown && in.input_shown && in.perf_corner == in.input_corner;
    if (in.perf_shown) {
        out.perf.w = in.perf_w;
        out.perf.h = in.perf_h;
        out.perf.x = x_for(in.perf_corner, in.perf_w);
        out.perf.y = IsTop(in.perf_corner) ? in.margin : in.screen_h - in.margin - in.perf_h;
    }
    if (in.input_shown) {
        out.input.w = in.input_w;
        out.input.h = in.input_h;
        out.input.x = x_for(in.input_corner, in.input_w);
        out.input.y = IsTop(in.input_corner) ? in.margin : in.screen_h - in.margin - in.input_h;
    }

    if (same_corner) {
        if (IsTop(in.perf_corner)) {
            out.perf.y = in.margin;
            out.input.y = out.perf.y + in.perf_h + in.gap;
            if (in.hud_shown && OverlapX(out.perf, out.hud)) {
                out.perf.y = hud_bottom;
                out.input.y = out.perf.y + in.perf_h + in.gap;
            }
        } else {
            out.perf.y = in.screen_h - in.margin - in.perf_h;
            out.input.y = out.perf.y - in.gap - in.input_h;
        }
        return out;
    }

    if (in.perf_shown && IsTop(in.perf_corner) && in.hud_shown && OverlapX(out.perf, out.hud)) {
        out.perf.y = hud_bottom;
    }
    if (in.input_shown && IsTop(in.input_corner) && in.hud_shown && OverlapX(out.input, out.hud)) {
        out.input.y = hud_bottom;
    }
    return out;
}

} // namespace debug_overlay
