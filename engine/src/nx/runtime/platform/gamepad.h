/* SPDX-License-Identifier: GPL-3.0-or-later
   Copyright 2026 the ScarletNX contributors */
/* SDL gamepad discovery and per-player input (backend/gamepad.c). */
#ifndef SNX_GAMEPAD_H
#define SNX_GAMEPAD_H
#include "common/cpu/aarch64/cpu.h"
#include "nx/runtime/ini.h"
#include "snx_settings.h"
#include "common/utilities/pad_map.h"
#include "nx/hle/services/hid.h"

#define SNX_GAMEPADS 8 /* one slot for each guest Npad player */
/* a gamepad the system added or removed (its SDL joystick id): opened, closed */
void gamepad_open(u32 id);
void gamepad_close(u32 id);
/* enumerate connected SDL joysticks at startup, or inspect one newly attached joystick */
void gamepad_scan(void);
void gamepad_detect(u32 id);
/* all open gamepads together, for the game's controller overlay and legacy callers */
void gamepad_state(u64* buttons, i32 sticks[4]);
void gamepad_state_slot(int slot, u64* buttons, i32 sticks[4]);
int gamepad_slot_type(int slot); /* SDL_GamepadType, or SDL_GAMEPAD_TYPE_UNKNOWN */
int gamepad_slot_connected(int slot);
u32 gamepad_slot_id(int slot); /* SDL joystick instance ID, 0 for an empty slot */
void gamepad_motion(int slot, PadMotion out[2]);
/* the HidNpadButton bit one of a gamepad's buttons (an SDL_GamepadButton) is, as the game reads it; 0 for none */
u64 gamepad_button(u32 id, int button);
/* legacy combined rumble, played on every open gamepad that can vibrate */
void gamepad_rumble(u32 left, u32 right);
/* one guest player's vibration (hid.h's PadState.rumble), played on that slot's gamepad each frame */
void gamepad_rumble_slot(int slot, u32 left, u32 right);
/* the settings are g_settings' (settings.txt: swap_a_b, stick_dead_zone, vibration, background_input, pair_joy_cons,
   button_map), kept in the game's .ini; the game's menu changes them under ui_lock. What gamepad_map reads into: */
typedef struct {
    SnxPadMap own; /* the player's map, SNX_PAD_UNSET where a control sends the button in its place */
} SnxGamepadConfig;
SnxGamepadConfig* gamepad_config(void);
void gamepad_store_player_map(int player); /* a player's own (0 to SNX_GAMEPADS - 1), to the .ini */
/* the open gamepads' names, from 0 on: NULL past the last. Under ui_lock */
const char* gamepad_name(int i);
/* the i that slot's gamepad (its player's) is in the three above, -1 for none. Under ui_lock */
int gamepad_of_player(int slot);
/* their tables (settings.h): g_gamepad_ini, keys gamepad_*; g_gamepad_map_ini, gamepad_map; g_gamepad_players_ini,
   gamepad_p<N>_*, their page in the menus */
/* each player's own, as Eden has them, in the game's .ini as gamepad_p<N>_* (N from 1); one left at its default takes
   the setting every player shares. Their values are g_settings' arrays by player: player_controller ("" the next to
   connect, else its SDL GUID, "/2" for the second alike), player_connected (0: the game never sees this player; player
   1 it always does), player_type (0: as the controller is; else 1 + the PadKind the game sees), player_swap_a_b (-1:
   gamepad_swap_ab's), player_vibration (-10: gamepad_rumble's), player_button_map. What its map reads into: */
typedef struct {
    int has_map;     /* 0: gamepad_map's */
    SnxPadMap own;   /* its map, SNX_PAD_UNSET where a control sends the button in its place */
} SnxPlayerConfig;
SnxPlayerConfig* gamepad_player(int player); /* 0 to SNX_GAMEPADS - 1 */
/* the player's controller's name, NULL when it has none. Under ui_lock */
const char* gamepad_player_name(int player);
/* the player's map as the menu shows it: its own over the every-player map, the positions filled, A and B swapped as its
   setting says; and its own map again or the every-player one (has_own 0). Under ui_lock. The map is too long for the
   window's settings queue, so these write it directly, as the legacy page did */
void gamepad_player_map_view(int player, SnxPadMap* shown, int* has_own, int* swap_ab);
void gamepad_player_map_store(int player, const SnxPadMap* own, int has_own);
int gamepad_player_seen(int slot);           /* whether the game sees the player whose pad is in slot */
int gamepad_player_kind(int slot, int kind); /* the PadKind it sees for that player: its type's, else kind */
int gamepad_ini(const char* key, const char* value); /* a key of the game's .ini: applied, 1; not one of these, 0 */

#endif
