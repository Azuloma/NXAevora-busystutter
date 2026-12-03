// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 the NXAevora contributors
// The Keyboard and Controllers pages of the engine menu and their key or
// gamepad capture (engine_menu_input.h). The model changes through
// imgui_keybind_set, imgui_keybind_capture, imgui_padmap_set and
// imgui_padmap_reset only; the pages read it with imgui_keybind_view and
// imgui_padmap_view.

#include "nx/gpu/vk/engine_menu_input.h"

#include <cstdio>

void EngineMenuPlayerItem(int index, const char* controller, char* out, size_t n) {
    if (out == nullptr || n == 0) return;
    if (index <= 0) {
        std::snprintf(out, n, "All players");
        return;
    }
    const char* name = controller != nullptr && controller[0] != 0 ? controller : "No controller";
    std::snprintf(out, n, "Player %d - %s", index, name);
}

int EngineMenuSwapIndex(int value) { return value < -1 ? 0 : value > 1 ? 2 : value + 1; }

int EngineMenuSwapValue(int index) { return index < 0 ? -1 : index > 2 ? 1 : index - 1; }

int EngineMenuRumbleSource(int value) { return value == -10 ? 0 : 1; }

int EngineMenuRumbleValue(int source, int value, int all_value) {
    if (source == 0) return -10;
    return value == -10 ? all_value : value;
}

int EngineMenuPlayerMapEdit(SnxPadMap* own, int* has_own, const SnxPadMap* shown, int swap_ab, int control, int bit) {
    if (own == nullptr || has_own == nullptr || shown == nullptr) return 0;
    SnxPadMap map = *shown;
    if (snx_pad_map_assign(&map, control, bit)) return 0;
    if (swap_ab) snx_pad_map_swap_ab(&map); // kept without the swap, which is applied over it
    *own = map;
    *has_own = 1;
    return 1;
}

bool EngineMenuCaptureFrame(EngineMenuCapture& capture) {
    const bool stop = capture.row != kEngineMenuCaptureNone && !capture.drawn;
    capture.drawn = false;
    return stop;
}

void EngineMenuCaptureStart(EngineMenuCapture& capture, int device, int row) {
    capture.device = device;
    capture.row = row;
    capture.unnamed = false;
    capture.drawn = true;
}

bool EngineMenuCaptureDrawn(EngineMenuCapture& capture, int device, bool page_open) {
    if (capture.device != device || capture.row == kEngineMenuCaptureNone) return false;
    if (page_open) {
        capture.drawn = true;
        return false;
    }
    return true;
}

void EngineMenuCaptureStop(EngineMenuCapture& capture) {
    capture.row = kEngineMenuCaptureNone;
    capture.device = ENGINE_MENU_CAPTURE_NONE;
}

void EngineMenuCaptureReset(EngineMenuCapture& capture) {
    capture.row = kEngineMenuCaptureNone;
    capture.device = ENGINE_MENU_CAPTURE_NONE;
    capture.drawn = false;
    capture.unnamed = false;
}

const char* EngineMenuPadChipText(const SnxPadMap* map, int bit) {
    if (map == nullptr) return "None";
    const int control = snx_pad_map_find(map, bit);
    switch (control) { // snx_pad_control_name has CP437 arrows, which the menu fonts do not have
        case SNX_PAD_UP: return "D-pad Up";
        case SNX_PAD_DOWN: return "D-pad Down";
        case SNX_PAD_LEFT: return "D-pad Left";
        case SNX_PAD_RIGHT: return "D-pad Right";
        default: return control < 0 ? "None" : snx_pad_control_name(control, nullptr);
    }
}

bool EngineMenuPadClearEnabled(const SnxPadMap* map, int bit) {
    return map != nullptr && snx_pad_map_find(map, bit) >= 0;
}

#ifndef ENGINE_MENU_PURE_TEST

#include "imgui.h"
#include "nx/gpu/vk/md3/md3_theme.h"
#include "nx/gpu/vk/md3/md3_widgets.h"

// The runtime's per-player map, its name and the lock: the map is up to 165 bytes, over the settings queue's 64, so the
// page reads and writes it under ui_lock, as the legacy page did.
extern "C" {
const char* gamepad_player_name(int player);
void gamepad_player_map_view(int player, SnxPadMap* shown, int* has_own, int* swap_ab);
void gamepad_player_map_store(int player, const SnxPadMap* own, int has_own);
void backend_pad_capture(int on);
int backend_pad_captured(int* control);
void ui_lock(void);
void ui_unlock(void);
}

namespace {

constexpr int kKeyNameMax = 64;
// The supporting text of a key row: the keys and the default mark.
constexpr int kKeyRowTextMax = IMGUI_KEYBIND_KEYS + 16;
constexpr int kCaptureCancelled = -1; // imgui_keybind_captured: Esc or a loss of the focus

// The right part of a key row holds the three text buttons of the old window.
constexpr float kKeyRowRightWidthPx = 280.0f;
// The right part of a button map row holds the chip and its two text buttons.
constexpr float kPadMapRightWidthPx = 240.0f;

constexpr const char* kKeyBindingsHelp =
    "Bind, then press the key. A key marked (default) is the default of its button. "
    "Esc cancels, and F1 to F12, Pause and Alt cannot be bound.";
constexpr const char* kKeyNoName = "That key has no name that can be saved, so it cannot be bound.";
constexpr const char* kKeyCaptureHint = "Press a key (Esc cancels)";
constexpr const char* kPadCaptureHint = "Press a button...";
constexpr const char* kPadCaptureHelp = "Press a gamepad button. Escape or a click cancels.";
constexpr const char* kKeyboardLocked = "keyboard_map is set on the command line for this run.";
constexpr const char* kButtonMapHelp =
    "The Switch button that each control of a gamepad sends. A button that another control sends "
    "goes to this one's old control, so no button is lost. This is the map of every player "
    "(a player's own gamepad_pN_map in the .ini goes over it).";
constexpr const char* kGamepadLocked = "gamepad_map is set on the command line for this run.";

EngineMenuCapture g_capture{kEngineMenuCaptureNone, ENGINE_MENU_CAPTURE_NONE, false, false};

void CaptureStop() {
    if (g_capture.row == kEngineMenuCaptureNone) return;
    if (g_capture.device == ENGINE_MENU_CAPTURE_KEYBOARD)
        imgui_keybind_capture(0);
    else if (g_capture.device == ENGINE_MENU_CAPTURE_GAMEPAD)
        backend_pad_capture(0);
    EngineMenuCaptureStop(g_capture);
}

void CaptureStart(int device, int row) {
    EngineMenuCaptureStart(g_capture, device, row);
    if (device == ENGINE_MENU_CAPTURE_KEYBOARD)
        imgui_keybind_capture(1);
    else if (device == ENGINE_MENU_CAPTURE_GAMEPAD)
        backend_pad_capture(1);
}

// The key that the capture took goes to the row that asked for it; a cancel or
// an unnamed key ends the wait.
void CaptureTake(const ImguiKeybind* keys) {
    if (g_capture.device != ENGINE_MENU_CAPTURE_KEYBOARD || g_capture.row == kEngineMenuCaptureNone ||
        keys == nullptr)
        return;
    char key[kKeyNameMax];
    const int result = imgui_keybind_captured(key, sizeof key);
    if (result == 0) return;
    if (result > 0) imgui_keybind_set(keys[g_capture.row].button, key);
    g_capture.unnamed = result < 0 && result != kCaptureCancelled;
    EngineMenuCaptureStop(g_capture);
}

// The control that the gamepad capture took: -1 while it waits, -2 when Esc or a
// click cancelled it, else the control.
int PadCaptureTake() {
    if (g_capture.device != ENGINE_MENU_CAPTURE_GAMEPAD || g_capture.row == kEngineMenuCaptureNone) return -1;
    int control = -1;
    const int result = backend_pad_captured(&control);
    if (result == 0) return -1;
    EngineMenuCaptureStop(g_capture);
    return result > 0 ? control : -2;
}

void DrawKeyRow(const ImguiKeybind& bind, int row, bool menu_open) {
    const md3::Theme& theme = md3::CurrentTheme();
    const float s = theme.scale;
    const bool capturing = g_capture.device == ENGINE_MENU_CAPTURE_KEYBOARD && g_capture.row == row;
    char text[kKeyRowTextMax];
    if (bind.custom)
        std::snprintf(text, sizeof text, "%s", bind.keys);
    else
        std::snprintf(text, sizeof text, "%s (default)", bind.keys);
    char id[32];
    std::snprintf(id, sizeof id, "##key_%d", row);
    ImGui::PushID(row);
    md3::RowBegin(id, bind.button, capturing ? kKeyCaptureHint : text, false,
                  kKeyRowRightWidthPx * s, md3::kButtonHeightPx * s);
    ImGui::BeginDisabled(!menu_open);
    if (md3::Button("##bind", capturing ? "Cancel" : "Bind", md3::ButtonKind::Text)) {
        if (capturing)
            CaptureStop();
        else
            CaptureStart(ENGINE_MENU_CAPTURE_KEYBOARD, row);
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (md3::Button("##none", "None", md3::ButtonKind::Text)) imgui_keybind_set(bind.button, "None");
    ImGui::SameLine();
    ImGui::BeginDisabled(!bind.custom);
    if (md3::Button("##default", "Default", md3::ButtonKind::Text))
        imgui_keybind_set(bind.button, nullptr);
    ImGui::EndDisabled();
    md3::RowEnd();
    ImGui::PopID();
}

void DrawKeyBindings(bool menu_open) {
    if (md3::AnyPopupOpen()) CaptureStop();
    if (EngineMenuCaptureDrawn(g_capture, ENGINE_MENU_CAPTURE_KEYBOARD, menu_open)) CaptureStop();
    ImguiKeybind keys[IMGUI_KEYBIND_COUNT];
    imgui_keybind_view(keys);
    CaptureTake(keys);
    md3::SectionTitle("Key bindings");
    md3::BodyText(kKeyBindingsHelp);
    if (g_capture.unnamed) md3::BodyText(kKeyNoName);
    const bool locked = keys[0].locked != 0;
    if (locked) md3::BodyText(kKeyboardLocked);
    ImGui::BeginDisabled(locked);
    for (int row = 0; row < IMGUI_KEYBIND_COUNT; ++row) DrawKeyRow(keys[row], row, menu_open);
    if (md3::Button("##key_reset_all", "Reset all to the defaults", md3::ButtonKind::Outlined))
        imgui_keybind_set(nullptr, nullptr);
    ImGui::EndDisabled();
}

constexpr int kPlayerAll = 0;
constexpr int kPlayerItemMax = 64;
constexpr float kPlayerRowWidthPx = 360.0f;
constexpr float kPlayerComboWidthPx = 220.0f;
constexpr float kPlayerSliderWidthPx = 240.0f;

constexpr const char* kPlayerCardId = "##controllers_player_card";
constexpr const char* kSettingsCardId = "##controllers_settings_card";
constexpr const char* kMapCardId = "##controllers_map_card";
constexpr const char* kUseAllDialogId = "controllers_use_all_dialog";
constexpr const char* kUseAllTitle = "Use the All map?";
constexpr const char* kUseAllFormat = "Player %d will use the map of All players. Its own map is deleted.";
constexpr float kUseAllDialogWidthPx = 360.0f;
constexpr const char* kDeadzoneLine = "Deadzone applies to all players.";
constexpr const char* kUsesAllMapLine = "Uses the map of All players.";
constexpr const char* kOwnMapFormat = "Player %d has its own map.";

int g_player = kPlayerAll; // 0 every player's, 1 to ENGINE_MENU_PLAYERS a player's
bool g_use_all_requested = false;
int g_use_all_player = 0;

void PlayerKey(int player, const char* suffix, char* out, size_t n) {
    std::snprintf(out, n, "gamepad_p%d_%s", player, suffix);
}

bool ReadPlayerRow(const char* key, ImguiSettingRow* row) { return key != nullptr && imgui_settings_row_key(key, row); }

void DrawPlayerCard() {
    const md3::Theme& theme = md3::CurrentTheme();
    const float s = theme.scale;
    char storage[ENGINE_MENU_PLAYER_ITEMS][kPlayerItemMax];
    const char* items[ENGINE_MENU_PLAYER_ITEMS];
    ui_lock();
    for (int i = 0; i < ENGINE_MENU_PLAYER_ITEMS; ++i) {
        EngineMenuPlayerItem(i, i == kPlayerAll ? nullptr : gamepad_player_name(i - 1), storage[i], sizeof storage[i]);
        items[i] = storage[i];
    }
    ui_unlock();
    md3::CardBegin(kPlayerCardId);
    md3::SectionTitle("Player");
    md3::RowBegin("##controllers_player", "Player", nullptr, false, kPlayerRowWidthPx * s,
                  md3::kDropdownHeightPx * s);
    int chosen = g_player;
    if (md3::Combo("##player", &chosen, items, ENGINE_MENU_PLAYER_ITEMS) && chosen != g_player) {
        CaptureStop();
        g_player = chosen;
    }
    md3::RowEnd();
    md3::CardEnd();
}

void DrawSwapRow(int player) {
    char key[32];
    PlayerKey(player, "swap_ab", key, sizeof key);
    ImguiSettingRow row{};
    if (!ReadPlayerRow(key, &row)) return;
    const md3::Theme& theme = md3::CurrentTheme();
    const float s = theme.scale;
    const bool locked = (row.flags & IMGUI_SETTING_LOCKED) != 0;
    static const char* const items[3] = {"As All", "Off", "On"};
    const int index = EngineMenuSwapIndex(row.ivalue);
    ImGui::BeginDisabled(locked);
    md3::RowBegin("##player_swap_ab", "Swap A and B", nullptr, false, kPlayerComboWidthPx * s,
                  md3::kDropdownHeightPx * s);
    int chosen = index;
    if (md3::Combo("##swap", &chosen, items, 3) && chosen != index) {
        char value[8];
        std::snprintf(value, sizeof value, "%d", EngineMenuSwapValue(chosen));
        imgui_settings_set(row.key, value);
    }
    md3::RowEnd();
    ImGui::EndDisabled();
}

void DrawRumbleRows(int player, int all_value) {
    char key[32];
    PlayerKey(player, "rumble", key, sizeof key);
    ImguiSettingRow row{};
    if (!ReadPlayerRow(key, &row)) return;
    const md3::Theme& theme = md3::CurrentTheme();
    const float s = theme.scale;
    const bool locked = (row.flags & IMGUI_SETTING_LOCKED) != 0;
    static const char* const sources[2] = {"As All", "Own"};
    const int value = row.ivalue;
    int source = EngineMenuRumbleSource(value);
    ImGui::BeginDisabled(locked);
    md3::RowBegin("##player_rumble_source", "Rumble source", nullptr, false, kPlayerComboWidthPx * s,
                  md3::kDropdownHeightPx * s);
    int chosen = source;
    if (md3::Combo("##source", &chosen, sources, 2) && chosen != source) {
        source = chosen;
        char text[8];
        std::snprintf(text, sizeof text, "%d", EngineMenuRumbleValue(chosen, value, all_value));
        imgui_settings_set(row.key, text);
    }
    md3::RowEnd();
    ImGui::EndDisabled();
    if (source == 0) return;
    const int current = EngineMenuRumbleValue(1, value, all_value);
    int shown = current;
    ImGui::BeginDisabled(locked);
    md3::RowBegin("##player_rumble", "Rumble", nullptr, false, kPlayerSliderWidthPx * s,
                  md3::kSliderItemHeightPx * s);
    if (md3::SliderInt("##rumble", &shown, 0, 100, 10, "%d") && shown != current) {
        char text[8];
        std::snprintf(text, sizeof text, "%d", shown);
        imgui_settings_set(row.key, text);
    }
    md3::RowEnd();
    ImGui::EndDisabled();
}

void DrawControllerSettings(const char* model_page_name) {
    md3::CardBegin(kSettingsCardId);
    md3::SectionTitle("Settings");
    if (g_player == kPlayerAll) {
        EngineMenuDrawSettingsPage(model_page_name);
    } else {
        ImguiSettingRow rumble{};
        const int all_value = ReadPlayerRow("gamepad_rumble", &rumble) ? rumble.ivalue : 100;
        DrawSwapRow(g_player);
        DrawRumbleRows(g_player, all_value);
        md3::BodyText(kDeadzoneLine);
    }
    md3::CardEnd();
}

// The map as pad_map.h sees it: the view's bits, IMGUI_PADMAP_NONE (-1) for none.
SnxPadMap PadMapFromView(const ImguiPadMap& view) {
    SnxPadMap map{};
    for (int control = 0; control < SNX_PAD_CONTROLS; ++control)
        map.bit[control] = static_cast<signed char>(view.bit[control]);
    return map;
}

enum { kPadRowNone, kPadRowBind, kPadRowCancel, kPadRowClear };

// One row of a button map, by console button: its label, the control that sends
// it now, Bind (Cancel while it waits) and Clear.
int DrawPadRow(int bit, const SnxPadMap* map, bool capturing, const char* id) {
    const md3::Theme& theme = md3::CurrentTheme();
    const float s = theme.scale;
    ImGui::PushID(bit);
    md3::RowBegin(id, imgui_padmap_button_name(bit), nullptr, false, kPadMapRightWidthPx * s,
                  md3::kButtonHeightPx * s);
    md3::Chip(capturing ? kPadCaptureHint : EngineMenuPadChipText(map, bit));
    ImGui::SameLine();
    const bool bind = md3::Button("##bind", capturing ? "Cancel" : "Bind", md3::ButtonKind::Text);
    ImGui::SameLine();
    ImGui::BeginDisabled(!EngineMenuPadClearEnabled(map, bit));
    const bool clear = md3::Button("##clear", "Clear", md3::ButtonKind::Text);
    ImGui::EndDisabled();
    md3::RowEnd();
    ImGui::PopID();
    if (bind) return capturing ? kPadRowCancel : kPadRowBind;
    if (clear) return kPadRowClear;
    return kPadRowNone;
}

// The write path of a player's map: the view read, edited and stored under one
// ui_lock, so an .ini reload between them is not overwritten. No ImGui call in
// the lock. Nothing is stored when the change cannot be applied.
bool ApplyPlayerPadChange(int player, int control, int bit) {
    SnxPadMap shown{};
    SnxPadMap own{};
    int has_own = 0, swap_ab = 0;
    ui_lock();
    gamepad_player_map_view(player - 1, &shown, &has_own, &swap_ab);
    int own_flag = has_own;
    const int changed = EngineMenuPlayerMapEdit(&own, &own_flag, &shown, swap_ab, control, bit);
    if (changed) gamepad_player_map_store(player - 1, &own, 1);
    ui_unlock();
    return changed != 0;
}

// The Clear of a player's map: the control that sends the button and its write
// are found and made under one ui_lock, so an .ini reload between the menu's
// read and this call cannot clear another control. No ImGui call in the lock.
bool ClearPlayerPadButton(int player, int bit) {
    SnxPadMap shown{};
    SnxPadMap own{};
    int has_own = 0, swap_ab = 0;
    ui_lock();
    gamepad_player_map_view(player - 1, &shown, &has_own, &swap_ab);
    const int control = snx_pad_map_find(&shown, bit);
    int changed = 0;
    if (control >= 0) {
        int own_flag = has_own;
        changed = EngineMenuPlayerMapEdit(&own, &own_flag, &shown, swap_ab, control, SNX_PAD_NONE);
        if (changed) gamepad_player_map_store(player - 1, &own, 1);
    }
    ui_unlock();
    return changed != 0;
}

void DrawAllMap() {
    ImguiPadMap view;
    imgui_padmap_view(&view);
    SnxPadMap shown = PadMapFromView(view);
    if (g_capture.device == ENGINE_MENU_CAPTURE_GAMEPAD) {
        const int bit = g_capture.row;
        const int control = PadCaptureTake();
        if (control >= 0) {
            imgui_padmap_set(control, bit);
            EngineMenuCaptureStop(g_capture);
            imgui_padmap_view(&view);
            shown = PadMapFromView(view);
        }
    }
    md3::BodyText(kButtonMapHelp);
    if (view.locked) md3::BodyText(kGamepadLocked);
    ImGui::BeginDisabled(view.locked != 0);
    for (int bit = 0; bit < SNX_PAD_BUTTONS; ++bit) {
        const bool capturing = g_capture.device == ENGINE_MENU_CAPTURE_GAMEPAD && g_capture.row == bit;
        const int action = DrawPadRow(bit, &shown, capturing, "##pad");
        if (action == kPadRowBind) {
            CaptureStart(ENGINE_MENU_CAPTURE_GAMEPAD, bit);
        } else if (action == kPadRowCancel) {
            CaptureStop();
        } else if (action == kPadRowClear) {
            const int control = snx_pad_map_find(&shown, bit);
            if (control >= 0) imgui_padmap_set(control, SNX_PAD_NONE);
        }
    }
    if (g_capture.device == ENGINE_MENU_CAPTURE_GAMEPAD) md3::BodyText(kPadCaptureHelp);
    ImGui::BeginDisabled(!view.custom);
    if (md3::Button("##padmap_reset", "Reset to the console's layout", md3::ButtonKind::Outlined))
        imgui_padmap_reset();
    ImGui::EndDisabled();
    ImGui::EndDisabled();
}

void DrawPlayerMap(int player) {
    SnxPadMap shown{};
    int has_own = 0, swap_ab = 0;
    ui_lock();
    gamepad_player_map_view(player - 1, &shown, &has_own, &swap_ab);
    ui_unlock();
    if (g_capture.device == ENGINE_MENU_CAPTURE_GAMEPAD) {
        const int bit = g_capture.row;
        const int control = PadCaptureTake();
        if (control >= 0) {
            ApplyPlayerPadChange(player, control, bit);
            EngineMenuCaptureStop(g_capture);
            ui_lock();
            gamepad_player_map_view(player - 1, &shown, &has_own, &swap_ab);
            ui_unlock();
        }
    }
    if (has_own) {
        char line[48];
        std::snprintf(line, sizeof line, kOwnMapFormat, player);
        md3::BodyText(line);
    } else {
        md3::BodyText(kUsesAllMapLine);
    }
    for (int bit = 0; bit < SNX_PAD_BUTTONS; ++bit) {
        const bool capturing = g_capture.device == ENGINE_MENU_CAPTURE_GAMEPAD && g_capture.row == bit;
        const int action = DrawPadRow(bit, &shown, capturing, "##player_pad");
        if (action == kPadRowBind) {
            CaptureStart(ENGINE_MENU_CAPTURE_GAMEPAD, bit);
        } else if (action == kPadRowCancel) {
            CaptureStop();
        } else if (action == kPadRowClear) {
            if (ClearPlayerPadButton(player, bit)) has_own = 1;
        }
    }
    if (g_capture.device == ENGINE_MENU_CAPTURE_GAMEPAD) md3::BodyText(kPadCaptureHelp);
    if (!has_own) return;
    ImGui::Spacing();
    if (md3::Button("##player_map_use_all", "Use the All map", md3::ButtonKind::Outlined)) {
        g_use_all_requested = true;
        g_use_all_player = player;
    }
}

void DrawButtonMapCard() {
    md3::CardBegin(kMapCardId);
    md3::SectionTitle("Button map");
    if (g_player == kPlayerAll)
        DrawAllMap();
    else
        DrawPlayerMap(g_player);
    md3::CardEnd();
}

// The confirm dialog of "Use the All map", with the focus on Cancel. Use All deletes the player's own map.
void DrawUseAllDialog() {
    if (g_use_all_requested) {
        g_use_all_requested = false;
        md3::DialogOpen(kUseAllDialogId);
    }
    const float s = md3::CurrentTheme().scale;
    const bool open = md3::DialogBegin(kUseAllDialogId, kUseAllTitle, kUseAllDialogWidthPx * s);
    if (open) {
        char body[128];
        std::snprintf(body, sizeof body, kUseAllFormat, g_use_all_player);
        md3::BodyText(body);
        ImGui::Spacing();
        if (md3::Button("##player_map_cancel", "Cancel", md3::ButtonKind::Text)) md3::DialogClose();
        ImGui::SetItemDefaultFocus();
        ImGui::SameLine();
        if (md3::Button("##player_map_use_all_confirm", "Use All", md3::ButtonKind::Filled)) {
            ui_lock();
            gamepad_player_map_store(g_use_all_player - 1, nullptr, 0);
            ui_unlock();
            md3::DialogClose();
        }
    }
    md3::DialogEnd(open);
}

} // namespace

void EngineMenuInputPage(bool keyboard_drawn, bool controllers_drawn) {
    if (g_capture.device == ENGINE_MENU_CAPTURE_KEYBOARD && !keyboard_drawn) CaptureStop();
    if (g_capture.device == ENGINE_MENU_CAPTURE_GAMEPAD && !controllers_drawn) CaptureStop();
}

void EngineMenuDrawKeyboardPage(bool menu_open) { DrawKeyBindings(menu_open); }

void EngineMenuDrawControllersPage(const char* model_page_name, bool menu_open) {
    if (model_page_name == nullptr) return;
    if (md3::AnyPopupOpen()) CaptureStop();
    if (EngineMenuCaptureDrawn(g_capture, ENGINE_MENU_CAPTURE_GAMEPAD, menu_open)) CaptureStop();
    DrawPlayerCard();
    ImGui::Spacing();
    DrawControllerSettings(model_page_name);
    ImGui::Spacing();
    DrawButtonMapCard();
    DrawUseAllDialog();
}

void EngineMenuInputFrameBegin() {
    if (EngineMenuCaptureFrame(g_capture)) CaptureStop();
}

void EngineMenuInputReset() {
    if (g_capture.device == ENGINE_MENU_CAPTURE_KEYBOARD)
        imgui_keybind_capture(0);
    else if (g_capture.device == ENGINE_MENU_CAPTURE_GAMEPAD)
        backend_pad_capture(0);
    EngineMenuCaptureReset(g_capture);
}

#endif // ENGINE_MENU_PURE_TEST
