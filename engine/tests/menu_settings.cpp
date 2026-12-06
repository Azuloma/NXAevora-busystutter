// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 the NXAevora contributors
// The engine menu's settings pages' pure rules (src/nx/gpu/vk/menu_settings.cpp):
// the widget of a row, the rows that an anti-aliasing and upscaler value hide,
// the two groups of the Performance page, and the number that a number field
// commits. Every expected value comes from the decisions: presets before the
// Off|On switch before the other words before the slider before the number
// field, 64 slider steps and not 65, the five main keys in their order and the
// other rows in model order, and a whole number in range alone.

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "nx/gpu/vk/menu_settings.h"

namespace {

void Check(bool ok, const char* what) {
    if (ok) return;
    std::fprintf(stderr, "FAIL: %s\n", what);
    std::exit(1);
}

ImguiSettingRow Row(int type, double lo, double hi, int step, int has_words, int presets,
                    const char* words = nullptr) {
    ImguiSettingRow row{};
    row.key = "key";
    row.name = "Key";
    row.help = "";
    row.type = type;
    row.lo = lo;
    row.hi = hi;
    row.step = step;
    row.has_words = has_words;
    row.words = words;
    row.presets = presets;
    return row;
}

void CheckWidget(const ImguiSettingRow& row, int expected, const char* what) {
    Check(menu_settings_widget(&row) == expected, what);
}

void CheckNumber(const char* text, int lo, int hi, bool ok, int expected, const char* what) {
    int value = -12345;
    const int result = menu_parse_number(text, lo, hi, &value);
    Check((result != 0) == ok, what);
    if (ok) Check(value == expected, what);
}

void CheckDisabled(int index, const int* disabled, int count, bool expected, const char* what) {
    Check((menu_combo_item_disabled(index, disabled, count) != 0) == expected, what);
}

} // namespace

int main() {
    // Decision 5: presets first, then words, then the 0/1 switch, then the slider, then the number field.
    CheckWidget(Row(IMGUI_SETTING_INT, 10, 1000, 1, 0, 7), MENU_WIDGET_COMBO, "a row with presets is a combo");
    CheckWidget(Row(IMGUI_SETTING_INT, 0, 3, 1, 1, 0), MENU_WIDGET_COMBO, "an int with words is a combo");
    CheckWidget(Row(IMGUI_SETTING_TEXT, 0, 0, 1, 1, 0), MENU_WIDGET_COMBO, "a text with words is a combo");
    CheckWidget(Row(IMGUI_SETTING_INT, 0, 1, 1, 0, 0), MENU_WIDGET_SWITCH, "an int from 0 to 1 is a switch");
    CheckWidget(Row(IMGUI_SETTING_INT, 0, 1, 1, 1, 0, "Off|On"), MENU_WIDGET_SWITCH,
                "an int from 0 to 1 with the words Off|On is a switch");
    CheckWidget(Row(IMGUI_SETTING_INT, 0, 1, 1, 1, 3, "Off|On"), MENU_WIDGET_COMBO,
                "an int from 0 to 1 with Off|On and presets stays a combo");
    CheckWidget(Row(IMGUI_SETTING_INT, 0, 1, 1, 1, 0, "Low|High"), MENU_WIDGET_COMBO,
                "an int from 0 to 1 with other two words stays a combo");
    CheckWidget(Row(IMGUI_SETTING_INT, 0, 2, 1, 1, 0, "Off|On"), MENU_WIDGET_COMBO,
                "an int from 0 to 2 with words stays a combo");
    CheckWidget(Row(IMGUI_SETTING_INT, 0, 10, 1, 0, 0), MENU_WIDGET_SLIDER, "a short int range is a slider");
    CheckWidget(Row(IMGUI_SETTING_INT, 0, 100, 1, 0, 0), MENU_WIDGET_NUMBER, "a long int range is a number field");
    CheckWidget(Row(IMGUI_SETTING_FLOAT, 0, 1, 1, 0, 0), MENU_WIDGET_SLIDER_FLOAT, "a float with a range is a slider");
    CheckWidget(Row(IMGUI_SETTING_TEXT, 0, 0, 1, 0, 0), MENU_WIDGET_TEXT_FIELD, "a text with no words is a text field");
    CheckWidget(Row(IMGUI_SETTING_TEXT, 0, 0, 1, 1, 0), MENU_WIDGET_COMBO, "a text with words stays a combo");
    Check(menu_settings_widget(nullptr) == MENU_WIDGET_UNSUPPORTED, "a null row has no widget");

    // A float row: a real range is the slider, presets keep the combo, and no range has no widget.
    CheckWidget(Row(IMGUI_SETTING_FLOAT, 0.0, 2.0, 1, 0, 0), MENU_WIDGET_SLIDER_FLOAT, "a float 0 to 2 is a slider");
    CheckWidget(Row(IMGUI_SETTING_FLOAT, 0.1, 5.0, 1, 0, 0), MENU_WIDGET_SLIDER_FLOAT, "a float 0.1 to 5 is a slider");
    CheckWidget(Row(IMGUI_SETTING_FLOAT, 0, 2, 1, 0, 3), MENU_WIDGET_COMBO, "a float with presets is a combo");
    CheckWidget(Row(IMGUI_SETTING_FLOAT, 1, 1, 1, 0, 0), MENU_WIDGET_UNSUPPORTED,
                "a float without a range has no widget");
    CheckWidget(Row(IMGUI_SETTING_FLOAT, 2, 1, 1, 0, 0), MENU_WIDGET_UNSUPPORTED,
                "a turned float range has no widget");
    CheckWidget(Row(IMGUI_SETTING_FLOAT, 0, HUGE_VAL, 1, 0, 0), MENU_WIDGET_UNSUPPORTED,
                "an endless float range has no widget");
    CheckWidget(Row(IMGUI_SETTING_FLOAT, -HUGE_VAL, 1, 1, 0, 0), MENU_WIDGET_UNSUPPORTED,
                "a float from -inf has no widget");

    // The edge of the slider: 64 steps is a slider, 65 is a number field. A step of 0 does not divide.
    CheckWidget(Row(IMGUI_SETTING_INT, 0, 640, 10, 0, 0), MENU_WIDGET_SLIDER, "64 steps is a slider");
    CheckWidget(Row(IMGUI_SETTING_INT, 0, 650, 10, 0, 0), MENU_WIDGET_NUMBER, "65 steps is a number field");
    CheckWidget(Row(IMGUI_SETTING_INT, 0, 10, 0, 0, 0), MENU_WIDGET_NUMBER, "a step of 0 is a number field");

    // Decision 5 of the task: the upscaler rows show only for TAA, and the quality row only while the upscaler is not Off.
    {
        ImguiSettingRow anti_aliasing = Row(IMGUI_SETTING_INT, 0, 3, 1, 1, 0, "Off|FXAA|SMAA|TAA");
        anti_aliasing.key = "anti_aliasing";
        ImguiSettingRow upscaler = Row(IMGUI_SETTING_INT, 0, 4, 1, 1, 0, "Off|DLSS|FSR|XeSS|Spatial");
        upscaler.key = "upscaler";
        ImguiSettingRow upscaler_row = upscaler;
        upscaler_row.key = "upscaler";
        ImguiSettingRow quality_row = upscaler;
        quality_row.key = "upscaling_quality";
        for (int aa = 0; aa < 4; ++aa) {
            anti_aliasing.ivalue = aa;
            for (int up = 0; up < 2; ++up) {
                upscaler.ivalue = up;
                const bool taa = aa == 3;
                Check((menu_settings_row_shown(&upscaler_row, &anti_aliasing, &upscaler) != 0) == taa,
                      "the upscaler row shows only for TAA");
                Check((menu_settings_row_shown(&quality_row, &anti_aliasing, &upscaler) != 0) == (taa && up != 0),
                      "the quality row shows only for TAA and an upscaler that is not Off");
            }
        }
        Check(menu_settings_row_shown(&anti_aliasing, &anti_aliasing, &upscaler) != 0,
              "another row of the page shows");
    }

    // Decision 7: a whole number in lo to hi, and an int overflow is a failure.
    CheckNumber("0", 0, 1000, true, 0, "0");
    CheckNumber("10", 10, 1000, true, 10, "lo");
    CheckNumber("1000", 10, 1000, true, 1000, "hi");
    CheckNumber("9", 10, 1000, false, 0, "lo - 1");
    CheckNumber("1001", 10, 1000, false, 0, "hi + 1");
    CheckNumber("", 10, 1000, false, 0, "an empty text");
    CheckNumber("12a", 10, 1000, false, 0, "a letter");
    CheckNumber("-5", 0, 1000, false, 0, "a negative number");
    CheckNumber("99999999999", 0, 1000, false, 0, "an int overflow");

    // A combo's disabled list: an index in it is disabled, and no list disables none.
    {
        const int disabled[2] = {1, 4};
        CheckDisabled(1, disabled, 2, true, "an item in the disabled list");
        CheckDisabled(4, disabled, 2, true, "the last item in the disabled list");
        CheckDisabled(0, disabled, 2, false, "an item not in the disabled list");
        CheckDisabled(2, disabled, 2, false, "a missing item of the disabled list");
        CheckDisabled(1, nullptr, 0, false, "no disabled list");
        CheckDisabled(1, disabled, 0, false, "an empty disabled list");
    }

    // Card 2 of the change: rows in sequence with the same group title, a row with no group, and hidden rows.
    {
        int starts[8] = {-1, -1, -1, -1, -1, -1, -1, -1};
        const char* a = "A";
        const char* b = "B";
        const char* run[4] = {a, a, nullptr, b};
        ImguiSettingRow run_rows[4]{};
        for (int i = 0; i < 4; ++i) run_rows[i].group = run[i];
        const int shown_run[4] = {1, 1, 1, 1};
        Check(menu_settings_cards(run_rows, shown_run, 4, starts, 8) == 2,
              "a row with no group joins the card of the row before it");
        Check(starts[0] == 0 && starts[1] == 3, "a new group starts a card");

        const char* hidden_first_groups[3] = {a, a, b};
        ImguiSettingRow hidden_first[3]{};
        for (int i = 0; i < 3; ++i) hidden_first[i].group = hidden_first_groups[i];
        const int shown_hidden_first[3] = {0, 1, 1};
        Check(menu_settings_cards(hidden_first, shown_hidden_first, 3, starts, 8) == 2,
              "a hidden first row of a group starts no card");
        Check(starts[0] == 1 && starts[1] == 2, "the card starts at the first shown row of the group");

        const char* middle_hidden_groups[3] = {a, b, a};
        ImguiSettingRow middle_hidden[3]{};
        for (int i = 0; i < 3; ++i) middle_hidden[i].group = middle_hidden_groups[i];
        const int shown_middle_hidden[3] = {1, 0, 1};
        Check(menu_settings_cards(middle_hidden, shown_middle_hidden, 3, starts, 8) == 1 && starts[0] == 0,
              "a hidden row ends no card");

        ImguiSettingRow plain[3]{};
        const int shown_plain[3] = {1, 1, 1};
        Check(menu_settings_cards(plain, shown_plain, 3, starts, 8) == 1 && starts[0] == 0,
              "a page with no group has one card");
        Check(menu_settings_cards(nullptr, shown_plain, 3, starts, 8) == 0, "no rows give no card");

        const char* hidden_groups[3] = {a, b, a};
        ImguiSettingRow all_hidden[3]{};
        for (int i = 0; i < 3; ++i) all_hidden[i].group = hidden_groups[i];
        const int shown_none[3] = {0, 0, 0};
        Check(menu_settings_cards(all_hidden, shown_none, 3, starts, 8) == 0, "all rows hidden give no card");

        int small[3] = {-1, -1, -1};
        const int shown_all[3] = {1, 1, 1};
        Check(menu_settings_cards(all_hidden, shown_all, 3, small, 2) == 3,
              "a max below the card count gives the full count");
        Check(small[0] == 0 && small[1] == 1 && small[2] == -1, "only max starts are written");
    }

    std::puts("menu_settings: ok");
    return 0;
}
