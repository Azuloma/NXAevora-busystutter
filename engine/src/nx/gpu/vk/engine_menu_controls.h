// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 the NXAevora contributors
// The On-screen controls page of the engine menu (engine_menu_controls.cpp): the pure rule of its "All" row and the
// page's three cards. The page reads its rows from the settings model (imgui_settings.h), so the menu and the .ini
// cannot differ.

#pragma once

#include "nx/gpu/vk/imgui_settings.h"

// The on-screen controls of vpad.h's VPAD_CONTROLS, in its order. settings.txt's list controls follows the same order.
enum { ENGINE_MENU_CONTROL_COUNT = 17 };

// The "All" row's value: true when every one of the count shown values is on. A NULL list is not all on.
bool EngineMenuControlsAllShown(const bool shown[ENGINE_MENU_CONTROL_COUNT]);

// A change of the "All" row: each of the count shown values becomes value. A NULL list changes nothing.
void EngineMenuControlsSetAll(bool shown[ENGINE_MENU_CONTROL_COUNT], bool value);

#if defined(__cplusplus) && !defined(ENGINE_MENU_PURE_TEST)
// The content of the On-screen controls page: the three cards and the reset dialog. engine_menu.cpp owns the page
// window and its scroll; this function draws the cards only.
void EngineMenuDrawOnScreenControlsPage(void);

// The settings row helper of engine_menu.cpp that the page needs.
void EngineMenuDrawSettingsRow(const ImguiSettingRow& row);
#endif
