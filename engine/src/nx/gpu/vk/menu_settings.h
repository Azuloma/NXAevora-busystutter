// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 the NXAevora contributors
// The rules of the engine menu's settings pages: which MD3 widget draws a row of
// the settings model (imgui_settings.h) and the number that a number field
// commits. No ImGui, so a test links this file alone.

#pragma once

#include "nx/gpu/vk/imgui_settings.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {
    MENU_WIDGET_COMBO = 0,    /* a choice of words or presets */
    MENU_WIDGET_NUMBER,       /* a number field */
    MENU_WIDGET_SWITCH,       /* an int from 0 to 1 */
    MENU_WIDGET_SLIDER,       /* an int whose range is at most 64 steps */
    MENU_WIDGET_SLIDER_FLOAT, /* a float whose range is real: the ImGui float slider */
    MENU_WIDGET_TEXT_FIELD,   /* a text with no words: the field edits the line */
    MENU_WIDGET_TEXT_ONLY,    /* a text with no words and no field: the supporting line alone */
    MENU_WIDGET_UNSUPPORTED   /* a row that no widget of these pages draws */
};

/* The widget of a row, from its type, flags, range, step, words and presets. A NULL row has no widget. */
int menu_settings_widget(const ImguiSettingRow* row);

/* 1 when row is drawn, 0 when it is hidden. The upscaler row shows only while anti_aliasing has the word TAA, and the
   upscaling quality row only then while upscaler is not the word Off. A row that is neither shows; a NULL row shows. */
int menu_settings_row_shown(const ImguiSettingRow* row, const ImguiSettingRow* anti_aliasing,
                            const ImguiSettingRow* upscaler);

/* The card starts of a settings page: out gets the index of the first shown row of each card, up to max, and
   the count is returned. Rows in sequence with the same group title form one card; a row with no group joins
   the card of the row before it; a row whose shown flag is 0 starts and ends no card. A NULL row list has no
   card. */
int menu_settings_cards(const ImguiSettingRow* rows, const int* shown, int count, int* out, int max);

/* 1 and the number in out when text is a whole number in lo to hi, else 0. An int overflow is a failure. */
int menu_parse_number(const char* text, int lo, int hi, int* out);

/* 1 when index is one of the count indexes of disabled, else 0. A NULL list or a count of 0 disables none. */
int menu_combo_item_disabled(int index, const int* disabled, int disabled_count);

#ifdef __cplusplus
}
#endif
