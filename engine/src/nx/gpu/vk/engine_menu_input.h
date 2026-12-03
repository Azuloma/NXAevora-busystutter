// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 the NXAevora contributors
// The Keyboard and Controllers pages of the engine menu, and the key or gamepad
// capture that ends when its page does not draw. The capture rule has no ImGui
// and no backend call, so the pure test checks it.

#pragma once

#include <stddef.h>

#include "nx/gpu/vk/imgui_settings.h"

// pad_map.h is a C header with no extern "C" guard.
#ifdef __cplusplus
extern "C" {
#endif
#include "common/utilities/pad_map.h"
#ifdef __cplusplus
}
#endif

// The Controllers page's player selector: "All players" and "Player 1" to "Player 8", each player with " - " and its
// controller's name, or "No controller".
enum { ENGINE_MENU_PLAYERS = 8, ENGINE_MENU_PLAYER_ITEMS = ENGINE_MENU_PLAYERS + 1 };
// Item index 0 is All players, 1 to ENGINE_MENU_PLAYERS a player; controller may be NULL when it has none.
void EngineMenuPlayerItem(int index, const char* controller, char* out, size_t n);

// Swap A/B: -1 is As All, 0 Off, 1 On. The dropdown shows them in that order.
int EngineMenuSwapIndex(int value);
int EngineMenuSwapValue(int index);

// Rumble: -10 is As All (source 0), 0 to 100 the player's own (source 1). Own starts from the value every player shares.
int EngineMenuRumbleSource(int value);
int EngineMenuRumbleValue(int source, int value, int all_value);

// A change of one map row: shown is the map as the page shows it (the player's own map, or the every-player map, with the
// positions filled and A and B swapped), so the new own map is a full copy of it with the row changed. Returns 0 when the
// change cannot be applied, and the own map is left alone.
int EngineMenuPlayerMapEdit(SnxPadMap* own, int* has_own, const SnxPadMap* shown, int swap_ab, int control, int bit);

// The devices of a capture, one at a time.
enum { ENGINE_MENU_CAPTURE_NONE, ENGINE_MENU_CAPTURE_KEYBOARD, ENGINE_MENU_CAPTURE_GAMEPAD };

// One capture: the row that waits (-1 for none), its device, whether its page
// drew in the current frame, and whether the last key has a name that the
// settings model can hold.
struct EngineMenuCapture {
    int row;
    int device;
    bool drawn;
    bool unnamed;
};

// The row of a capture that waits for no key or control.
inline constexpr int kEngineMenuCaptureNone = -1;

// A frame start: true when the capture must stop because its page did not draw
// in the frame before. It clears the draw flag for the new frame.
bool EngineMenuCaptureFrame(EngineMenuCapture& capture);

// A new capture of a row. It clears the "no name" flag.
void EngineMenuCaptureStart(EngineMenuCapture& capture, int device, int row);

// The capture's page drew in this frame. The page counts as drawn only while the
// menu is open; it returns true, so the caller stops the capture, when its capture
// runs and the page does not draw. The page of the other device does not keep it.
bool EngineMenuCaptureDrawn(EngineMenuCapture& capture, int device, bool page_open);

// The capture ends without a key or control.
void EngineMenuCaptureStop(EngineMenuCapture& capture);

// The state as at the start of the run.
void EngineMenuCaptureReset(EngineMenuCapture& capture);

// A page change: the capture of the page that does not draw ends.
void EngineMenuInputPage(bool keyboard_drawn, bool controllers_drawn);

// The chip of a button map row: the control that sends the console button now,
// "None" when no control sends it. Clear is enabled while a control sends it.
const char* EngineMenuPadChipText(const SnxPadMap* map, int bit);
bool EngineMenuPadClearEnabled(const SnxPadMap* map, int bit);

// The content of the engine menu's Keyboard and Controllers pages.
// engine_menu.cpp owns the card and the page title; these functions draw the
// content only.
void EngineMenuDrawKeyboardPage(bool menu_open);
void EngineMenuDrawControllersPage(const char* model_page_name, bool menu_open);

// The settings page helper of engine_menu.cpp that the pages above need.
void EngineMenuDrawSettingsPage(const char* model_page_name);

// The frame code: a capture that lost its page ends, and its backend capture
// goes off.
void EngineMenuInputFrameBegin();
// The ImGui context is made again.
void EngineMenuInputReset();
