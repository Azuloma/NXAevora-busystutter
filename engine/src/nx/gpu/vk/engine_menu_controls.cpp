// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 the NXAevora contributors
// The On-screen controls page of the engine menu (engine_menu_controls.h). Its
// settings rows come from the settings model by key, so their labels and help
// are the ones of settings.txt. The "All" row and the controls' switches are
// the page's own and share the legacy page's write path, vpad_ini and vpad_store_shown: the backend's change queue
// holds 16 entries and one change of All writes 17.

#include "nx/gpu/vk/engine_menu_controls.h"

bool EngineMenuControlsAllShown(const bool shown[ENGINE_MENU_CONTROL_COUNT]) {
    if (shown == nullptr) return false;
    for (int control = 0; control < ENGINE_MENU_CONTROL_COUNT; ++control)
        if (!shown[control]) return false;
    return true;
}

void EngineMenuControlsSetAll(bool shown[ENGINE_MENU_CONTROL_COUNT], bool value) {
    if (shown == nullptr) return;
    for (int control = 0; control < ENGINE_MENU_CONTROL_COUNT; ++control) shown[control] = value;
}

#ifndef ENGINE_MENU_PURE_TEST

#include <cstdio>

#include "imgui.h"
#include "nx/gpu/vk/engine_menu.h"
#include "nx/gpu/vk/md3/md3_theme.h"
#include "nx/gpu/vk/md3/md3_widgets.h"
// The runtime's headers hold C functions and have no extern "C" guard, and ui.h is C only (its cpu.h): a C++ unit
// declares the calls that it needs. The game's menu holds ui_lock while it changes the controls, and this page keeps
// the same rule.
extern "C" {
#include "nx/runtime/platform/log.h"
int vpad_ini(const char* key, const char* value);
void vpad_store_shown(int control);
void ui_lock(void);
void ui_unlock(void);
void vpad_edit(int on);
void vpad_reset_layout(void);
int prepare_screen_shown(void);
}

namespace {

constexpr const char* kControlsCardId = "##controls_card";
constexpr const char* kLayoutCardId = "##controls_layout_card";
constexpr const char* kButtonsCardId = "##controls_buttons_card";
constexpr const char* kControlsCardTitle = "On-screen controls";
constexpr const char* kLayoutCardTitle = "Layout";
constexpr const char* kButtonsCardTitle = "Buttons";

constexpr const char* kEditLabel = "Edit layout";
constexpr const char* kResetLabel = "Reset layout";
constexpr const char* kResetDialogId = "controls_reset_dialog";
constexpr const char* kResetTitle = "Reset the layout?";
constexpr const char* kResetBody = "All controls go back to their default place and size, and all are shown.";
constexpr float kResetDialogWidthPx = 340.0f;

constexpr const char* kAllRowId = "##controls_all_shown";
constexpr const char* kAllLabel = "All";
constexpr const char* kAllHelp = "Show every control";

constexpr int kControlsLogMax = 1;

// The settings of the first card, in the page's order.
constexpr const char* const kControlsKeys[] = {
    "controls",       "touch",        "controls_scale",   "controls_opacity",
    "controls_rel_center", "controls_dpad_slide", "controls_haptics",
};
constexpr int kControlsKeyCount = static_cast<int>(sizeof kControlsKeys / sizeof kControlsKeys[0]);

// A control shown or hidden, in VPAD_CONTROLS' order (settings.txt's list controls).
constexpr const char* const kShownKeys[ENGINE_MENU_CONTROL_COUNT] = {
    "controls_l_shown",       "controls_r_shown",        "controls_zl_shown",     "controls_zr_shown",
    "controls_minus_shown",   "controls_plus_shown",     "controls_capture_shown", "controls_home_shown",
    "controls_l3_shown",      "controls_r3_shown",       "controls_dpad_shown",   "controls_stick_l_shown",
    "controls_stick_r_shown", "controls_a_shown",        "controls_b_shown",      "controls_x_shown",
    "controls_y_shown",
};

bool g_reset_requested = false;

// The row of a settings key; a key that no table has writes one log line and gives false.
bool ReadRow(const char* key, ImguiSettingRow* row) {
    if (key == nullptr || row == nullptr) return false;
    if (imgui_settings_row_key(key, row)) return true;
    LOG_LIMIT(kControlsLogMax, "engine menu: the settings have no %s row\n", key);
    return false;
}

// The rows of the first card, drawn with the settings model's own rule.
void DrawControlsSettings() {
    for (int i = 0; i < kControlsKeyCount; ++i) {
        ImguiSettingRow row{};
        if (ReadRow(kControlsKeys[i], &row)) EngineMenuDrawSettingsRow(row);
    }
}

// "Edit layout" closes the menu and starts the controls' edit mode, as the legacy menu did. The info dialog of the
// mockup is not needed: the menu closes at once. The loading screen hides the controls, so they would be moved unseen:
// the legacy menu refused this start over it. The engine menu can be open over it (engine_menu_toggle has no test).
void DrawEditLayoutButton() {
    if (!md3::Button("##controls_edit_layout", kEditLabel, md3::ButtonKind::Filled)) return;
    if (prepare_screen_shown()) {
        LOG_LIMIT(kControlsLogMax, "engine menu: the layout cannot change under the loading screen\n");
        return;
    }
    engine_menu_close();
    ui_lock();
    vpad_edit(1);
    ui_unlock();
}

void DrawLayoutCard() {
    md3::CardBegin(kLayoutCardId);
    md3::SectionTitle(kLayoutCardTitle);
    DrawEditLayoutButton();
    ImguiSettingRow snap{};
    if (ReadRow("controls_snap", &snap)) EngineMenuDrawSettingsRow(snap);
    if (md3::Button("##controls_reset_layout", kResetLabel, md3::ButtonKind::ErrorOutlined))
        g_reset_requested = true;
    md3::CardEnd();
}

// The "All" row: its switch is on while every shown value is on, and a change sets all of them. This row and the
// single switches share the legacy page's path (vpad_ini then vpad_store_shown, under ui_lock): the backend's change
// queue holds 16 entries and one change of All writes 17, and this path applies them at once.
void DrawAllRow(const bool shown[ENGINE_MENU_CONTROL_COUNT], const bool present[ENGINE_MENU_CONTROL_COUNT]) {
    const md3::Theme& theme = md3::CurrentTheme();
    const float s = theme.scale;
    bool value = EngineMenuControlsAllShown(shown);
    md3::RowBegin(kAllRowId, kAllLabel, kAllHelp, false, md3::kSwitchWidthPx * s, md3::kSwitchHeightPx * s);
    if (md3::Switch(kAllRowId, &value)) {
        bool next[ENGINE_MENU_CONTROL_COUNT];
        for (int control = 0; control < ENGINE_MENU_CONTROL_COUNT; ++control) next[control] = shown[control];
        EngineMenuControlsSetAll(next, value);
        ui_lock();
        for (int control = 0; control < ENGINE_MENU_CONTROL_COUNT; ++control) {
            if (!present[control] || next[control] == shown[control]) continue;
            if (!vpad_ini(kShownKeys[control], next[control] ? "1" : "0")) {
                LOG_LIMIT(kControlsLogMax, "engine menu: the .ini has no %s row\n", kShownKeys[control]);
                continue;
            }
            vpad_store_shown(control);
        }
        ui_unlock();
    }
    md3::RowEnd();
}

// One control's switch: the label and help of the settings model's row, written through the same path as All.
void DrawShownRow(const ImguiSettingRow& row, int control) {
    const md3::Theme& theme = md3::CurrentTheme();
    const float s = theme.scale;
    char id[64];
    std::snprintf(id, sizeof id, "##shown_%s", row.key);
    bool value = row.ivalue != 0;
    md3::RowBegin(id, row.name, row.help, false, md3::kSwitchWidthPx * s, md3::kSwitchHeightPx * s);
    if (md3::Switch(id, &value)) {
        ui_lock();
        if (!vpad_ini(row.key, value ? "1" : "0"))
            LOG_LIMIT(kControlsLogMax, "engine menu: the .ini has no %s row\n", row.key);
        else
            vpad_store_shown(control);
        ui_unlock();
    }
    md3::RowEnd();
}

void DrawButtonsCard() {
    ImguiSettingRow rows[ENGINE_MENU_CONTROL_COUNT]{};
    bool shown[ENGINE_MENU_CONTROL_COUNT];
    bool present[ENGINE_MENU_CONTROL_COUNT];
    for (int control = 0; control < ENGINE_MENU_CONTROL_COUNT; ++control) {
        present[control] = ReadRow(kShownKeys[control], &rows[control]);
        shown[control] = present[control] && rows[control].ivalue != 0;
    }
    md3::CardBegin(kButtonsCardId);
    md3::SectionTitle(kButtonsCardTitle);
    DrawAllRow(shown, present);
    for (int control = 0; control < ENGINE_MENU_CONTROL_COUNT; ++control)
        if (present[control]) DrawShownRow(rows[control], control);
    md3::CardEnd();
}

// The confirm dialog of "Reset layout", with the focus on Cancel. Reset puts every place, size and shown value back.
void DrawResetDialog() {
    if (g_reset_requested) {
        g_reset_requested = false;
        md3::DialogOpen(kResetDialogId);
    }
    const float s = md3::CurrentTheme().scale;
    const bool open = md3::DialogBegin(kResetDialogId, kResetTitle, kResetDialogWidthPx * s);
    if (open) {
        md3::BodyText(kResetBody);
        ImGui::Spacing();
        if (md3::Button("##controls_reset_cancel", "Cancel", md3::ButtonKind::Text)) md3::DialogClose();
        // The dialog opens with the focus on Cancel, so a stray press does not reset the layout.
        ImGui::SetItemDefaultFocus();
        ImGui::SameLine();
        if (md3::Button("##controls_reset_confirm", "Reset", md3::ButtonKind::Filled)) {
            ui_lock();
            vpad_reset_layout();
            ui_unlock();
            md3::DialogClose();
        }
    }
    md3::DialogEnd(open);
}

} // namespace

void EngineMenuDrawOnScreenControlsPage(void) {
    md3::CardBegin(kControlsCardId);
    md3::SectionTitle(kControlsCardTitle);
    DrawControlsSettings();
    md3::CardEnd();

    ImGui::Spacing();
    DrawLayoutCard();

    ImGui::Spacing();
    DrawButtonsCard();

    DrawResetDialog();
}

#endif // ENGINE_MENU_PURE_TEST
