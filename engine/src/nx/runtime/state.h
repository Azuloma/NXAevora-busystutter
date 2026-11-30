/* SPDX-License-Identifier: GPL-3.0-or-later
   Copyright 2026 the ScarletNX contributors */
/* Save states (state.c): the whole game written to a file, and put back in the running process, its guest threads
   going on where they were. The frontend's thread calls state_save and state_load */
#ifndef SNX_STATE_H
#define SNX_STATE_H
#include "common/utilities/state_header.h" /* SnxStateHeader, which is C++ safe too: the Game page reads the list */
#include <stddef.h>

/* The slots that the Game page lists: the auto slot and the save_state_slots setting's most (32). A slot's text fields
   and its thumbnail are as the state file has them */
#define STATE_SLOTS_MAX 33
#define STATE_SLOT_WHEN 32
#define STATE_SLOT_WHY  96
#define STATE_THUMB_W   320
#define STATE_THUMB_H   180

/* a slot's copy for the renderer's thread: the state file's fields and a thumbnail in the caller's buffer */
typedef struct {
    char when[STATE_SLOT_WHEN]; /* when it was saved, and the play time then; "" for an empty slot */
    char why[STATE_SLOT_WHY];   /* why it can't be loaded, "" when it can */
    int used;                   /* the slot's file was read: when says what it holds */
    unsigned char thumb[STATE_THUMB_W * STATE_THUMB_H * 4]; /* RGBA8, zeroed when it has no thumbnail */
} StateSlotCopy;

#ifdef __cplusplus
extern "C" {
#endif
/* the game saved to path: 0, or -1 with the reason in why */
int state_save(const char* path, char* why, size_t whysize);
/* the state at path put in place of the running game: 0, or -1 with the reason in why when it was refused before
   anything changed (another game's state, another runtime's layout, a damaged file). A failure after that ends the
   game, as half a state can't run */
int state_load(const char* path, char* why, size_t whysize);
/* whether the state at path can be loaded into this game: 0, or -1 with the reason (the launcher's list) */
int state_check(const SnxStateHeader* h, char* why, size_t whysize);
/* a slot's file: <g_exedir>states/<exename>.<slot>.snxstate, slot a number or "auto" */
void state_path(char* out, size_t size, const char* slot);
/* the player's: a save, load or delete of slot (0 the auto slot, -1 the one F9 picked), done at the next state_poll,
   which says what came of it in a notification */
enum { STATE_SAVE = 1, STATE_LOAD, STATE_DELETE };
void state_ask(int op, int slot); /* the hotkeys' */
void state_slot_next(void); /* F9: the next slot, said with what it holds */
/* the same request from any thread: done at the next state_poll on the frontend's thread */
void state_request(int op, int slot);
/* the slot list read again at the next state_poll, from any thread: the Game page opens, or the slot count changed */
void state_slots_refresh(void);
/* The slots as last published, copied under ui_lock into out, max of them: the count copied (1 or more) when the list
   changed since *generation, which it sets; 0 when not changed; -1 for bad arguments. The caller owns out */
int state_slots_copy(StateSlotCopy* out, int max, unsigned* generation);
/* at each pass of the frontend's loop: an unattended run's saves and loads (the state_save and state_load settings),
   what the player asked for, and the slot list that the Game page reads */
void state_poll(void);
#ifdef __cplusplus
}
#endif

#endif
