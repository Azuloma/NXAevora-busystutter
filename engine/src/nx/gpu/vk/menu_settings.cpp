// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 the NXAevora contributors
// The engine menu's settings pages read these rules (menu_settings.h). A row of
// the settings model picks its widget from the model alone, so the pages show
// every row the model has, and the number field parses on its own.

#include "nx/gpu/vk/menu_settings.h"

#include <climits>
#include <cmath>
#include <cstddef>
#include <cstring>

namespace {

constexpr int kSliderMaxSteps = 64;

// The value of the word wanted in a row's words, from its lo and step: true when the row has it.
bool WordValue(const ImguiSettingRow* row, const char* wanted, int* value) {
    if (row == nullptr || row->words == nullptr || wanted == nullptr || value == nullptr) return false;
    const int step = row->step > 0 ? row->step : 1;
    const std::size_t wanted_length = std::strlen(wanted);
    int index = 0;
    for (const char* at = row->words; *at; ++index) {
        const char* end = std::strchr(at, '|');
        const std::size_t length = end != nullptr ? static_cast<std::size_t>(end - at) : std::strlen(at);
        if (length == wanted_length && std::strncmp(at, wanted, length) == 0) {
            *value = static_cast<int>(row->lo) + index * step;
            return true;
        }
        if (end == nullptr) break;
        at = end + 1;
    }
    return false;
}

} // namespace

extern "C" int menu_settings_widget(const ImguiSettingRow* row) {
    if (row == nullptr) return MENU_WIDGET_UNSUPPORTED;
    if (row->presets > 0) return MENU_WIDGET_COMBO;
    // An int from 0 to 1 whose two words are Off and On is the switch, before the words' combo rule.
    if (row->type == IMGUI_SETTING_INT && row->lo == 0.0 && row->hi == 1.0 && row->has_words &&
        row->words != nullptr && std::strcmp(row->words, "Off|On") == 0)
        return MENU_WIDGET_SWITCH;
    if (row->has_words && (row->type == IMGUI_SETTING_INT || row->type == IMGUI_SETTING_TEXT))
        return MENU_WIDGET_COMBO;
    if (row->type == IMGUI_SETTING_INT && row->lo == 0.0 && row->hi == 1.0) return MENU_WIDGET_SWITCH;
    if (row->type == IMGUI_SETTING_FLOAT) {
        // A float whose range is real takes the float slider; presets and a single value have their own widget above.
        if (std::isfinite(row->lo) && std::isfinite(row->hi) && row->lo < row->hi) return MENU_WIDGET_SLIDER_FLOAT;
        return MENU_WIDGET_UNSUPPORTED;
    }
    if (row->type == IMGUI_SETTING_INT) {
        // A step of 0 or less has no slider: the number field takes the value.
        if (row->lo <= row->hi && row->step > 0) {
            const double steps = (row->hi - row->lo) / static_cast<double>(row->step);
            if (steps <= static_cast<double>(kSliderMaxSteps)) return MENU_WIDGET_SLIDER;
        }
        return MENU_WIDGET_NUMBER;
    }
    if (row->type == IMGUI_SETTING_TEXT) return MENU_WIDGET_TEXT_FIELD;
    return MENU_WIDGET_UNSUPPORTED;
}

extern "C" int menu_settings_row_shown(const ImguiSettingRow* row, const ImguiSettingRow* anti_aliasing,
                                       const ImguiSettingRow* upscaler) {
    if (row == nullptr || row->key == nullptr) return 1;
    const bool upscaler_row = std::strcmp(row->key, "upscaler") == 0;
    const bool quality_row = std::strcmp(row->key, "upscaling_quality") == 0;
    if (!upscaler_row && !quality_row) return 1;
    int taa = 0;
    if (anti_aliasing == nullptr || !WordValue(anti_aliasing, "TAA", &taa) || anti_aliasing->ivalue != taa)
        return 0;
    if (upscaler_row) return 1;
    int off = 0;
    if (upscaler == nullptr || !WordValue(upscaler, "Off", &off) || upscaler->ivalue == off) return 0;
    return 1;
}

extern "C" int menu_settings_cards(const ImguiSettingRow* rows, const int* shown, int count, int* out, int max) {
    if (rows == nullptr || count <= 0) return 0;
    int cards = 0;
    const char* card_group = nullptr;
    bool have_card = false;
    for (int i = 0; i < count; ++i) {
        if (shown != nullptr && !shown[i]) continue;
        const char* group = rows[i].group;
        const bool new_card =
            !have_card || (group != nullptr && (card_group == nullptr || std::strcmp(group, card_group) != 0));
        if (!new_card) continue;
        if (out != nullptr && cards < max) out[cards] = i;
        ++cards;
        card_group = group;
        have_card = true;
    }
    return cards;
}

extern "C" int menu_combo_item_disabled(int index, const int* disabled, int disabled_count) {
    if (disabled == nullptr || disabled_count <= 0) return 0;
    for (int i = 0; i < disabled_count; ++i)
        if (disabled[i] == index) return 1;
    return 0;
}

extern "C" int menu_parse_number(const char* text, int lo, int hi, int* out) {
    if (text == nullptr || out == nullptr || lo > hi) return 0;
    int at = 0;
    bool negative = false;
    if (text[0] == '-') {
        negative = true;
        at = 1;
    }
    if (text[at] == '\0') return 0;
    long long value = 0;
    for (; text[at] != '\0'; ++at) {
        if (text[at] < '0' || text[at] > '9') return 0;
        value = value * 10 + (text[at] - '0');
        if (value > static_cast<long long>(INT_MAX) + 1) return 0;
    }
    if (negative) value = -value;
    if (value < static_cast<long long>(lo) || value > static_cast<long long>(hi)) return 0;
    *out = static_cast<int>(value);
    return 1;
}
