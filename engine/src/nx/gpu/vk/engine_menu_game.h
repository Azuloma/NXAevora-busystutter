// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 the NXAevora contributors
// The Game page of the engine menu (engine_menu_game.cpp): the labels and text
// formats of its read-only card, and the card, the Pause switch and the Exit
// button with its dialog. The text formats have no ImGui, so the pure test reads
// them.

#pragma once

#include "nx/runtime/state.h" /* StateSlotCopy and the STATE_* limits, which the save states' card reads */
#include <stddef.h>
#include <stdint.h>

// The rows of the read-only card, in the order of the page.
enum {
    ENGINE_MENU_GAME_TITLE,
    ENGINE_MENU_GAME_VERSION,
    ENGINE_MENU_GAME_TITLE_ID,
    ENGINE_MENU_GAME_CONTENT,
    ENGINE_MENU_GAME_PLAY_TIME,
    ENGINE_MENU_GAME_BUILD,
    ENGINE_MENU_GAME_ROW_COUNT
};

// The label of a row, "" outside the list.
const char* EngineMenuGameRowLabel(int row);

// The play time of ns nanoseconds as H:MM:SS, the hours without a limit: 0 ns is
// "0:00:00", 59.999 s is "0:00:59", 3661 s is "1:01:01" and 100 h is "100:00:00".
// A size of 0 writes nothing.
void EngineMenuGamePlayTime(uint64_t ns, char* out, size_t size);

// The title ID as 16 upper-case hex digits: 0x1 is "0000000000000001". A size of
// 0 writes nothing.
void EngineMenuGameTitleId(uint64_t id, char* out, size_t size);

// The save states' card (the Game page): the slot names, the buttons of a slot, the dialogs' texts and the cells of
// the thumbnail atlas. These rules have no ImGui, so the pure test reads them.
// The atlas is a grid of STATE_THUMB_W x STATE_THUMB_H cells, 6 columns by 6 rows (1920 x 1080, below the guaranteed
// 4096 limit); 36 cells cover STATE_SLOTS_MAX. A cell's index is the slot's index.
enum { ENGINE_MENU_THUMB_COLUMNS = 6, ENGINE_MENU_THUMB_ROWS = 6, ENGINE_MENU_THUMB_CELLS = 36 };
// The buttons that a slot's copy allows, as a mask.
enum { ENGINE_MENU_SLOT_SAVE = 1, ENGINE_MENU_SLOT_LOAD = 2, ENGINE_MENU_SLOT_DELETE = 4 };

// The slot's name: "Auto" for 0, "Slot N" for 1 to STATE_SLOTS_MAX - 1, "" outside that.
void EngineMenuGameSlotName(int slot, char* out, size_t size);
// The buttons of slot from its copy, and whether the host can load a save state at all: a mask of ENGINE_MENU_SLOT_*.
// The Auto slot has no Save; a used slot has Delete; a used slot with an empty why has Load too, when load_supported
// is set.
int EngineMenuGameSlotActions(int slot, const StateSlotCopy* copy, bool load_supported);
// "Load Slot N?" and "Delete Slot N?", with the auto slot's name.
void EngineMenuGameLoadTitle(int slot, char* out, size_t size);
void EngineMenuGameDeleteTitle(int slot, char* out, size_t size);
// The load dialog's body. The auto backup sentence comes only when auto_backup is set and the slot is not the auto
// slot, because a load of the auto slot keeps it.
void EngineMenuGameLoadBody(int slot, int auto_backup, char* out, size_t size);
// The UVs of the atlas cell of a slot, its two corners. Outside the grid all four are 0. A NULL pointer writes
// nothing.
void EngineMenuGameCellUv(int cell, float* u0, float* v0, float* u1, float* v1);

#if defined(__cplusplus) && !defined(ENGINE_MENU_PURE_TEST)
// The content of the Game page. engine_menu.cpp owns the page window and its
// scroll; this function draws the cards, the Pause switch and the Exit button.
void EngineMenuDrawGamePage(void);
#endif

// The Game page's C surface. A C++ unit cannot include main.h, clock.h, pause.h or overlay.h, whose cpu.h is C only
// (vpad.h keeps ui.h out of a C++ unit for the same reason): the page calls these instead, and the frontend's C side
// (sdl3.c) does the runtime's own work on the frontend's thread.
#ifdef __cplusplus
extern "C" {
#endif
typedef struct EngineMenuGameCard {
    char title[256];
    char version[16];
    char content[256];
    unsigned long long title_id;
} EngineMenuGameCard;

// main.c's snx_game_info: the values that do not change during a run.
void EngineMenuGameCardLoad(EngineMenuGameCard* out);
// clock.c's guest_ns, the play time's source.
unsigned long long EngineMenuGameElapsedNs(void);
// pause.c's game_player_paused, the player's pause alone.
int EngineMenuGamePlayerPaused(void);
// overlay.h's OVERLAY_ACTION_PAUSE and OVERLAY_ACTION_EXIT, done on the frontend's thread.
enum { ENGINE_MENU_GAME_PAUSE, ENGINE_MENU_GAME_EXIT };
void EngineMenuGameAction(int action);

// The save states' card (the Game page): state.c keeps the slot list, and the page reads a copy of it and sends its
// requests. The slots are state.h's StateSlotCopy, with its STATE_SLOTS_MAX, STATE_SLOT_WHEN, STATE_SLOT_WHY,
// STATE_THUMB_W, STATE_THUMB_H and STATE_SAVE, STATE_LOAD, STATE_DELETE.
// The slots changed since *generation, copied under the list's lock: the count (1 or more) and *generation set; 0 when
// the list did not change; -1 for bad arguments. The caller owns out and its thumbnails.
int EngineMenuStateSlotsCopy(StateSlotCopy* out, int max, unsigned* generation);
// A save, load or delete of slot (0 the auto slot), and the slot list read again: done on the frontend's thread.
void EngineMenuStateRequest(int op, int slot);
void EngineMenuStateRefresh(void);
// state.c's save_state_backup setting: whether a load saves the running game to the auto slot first.
int EngineMenuStateAutoBackup(void);
// mem.c's mem_restore_supported: whether this host can load a save state at all (0 on Windows, which has no alias
// pool).
int EngineMenuStateLoadSupported(void);
#ifdef __cplusplus
}
#endif
