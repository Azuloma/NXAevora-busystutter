/* SPDX-License-Identifier: GPL-3.0-or-later
   Copyright 2026 the NXAevora contributors */
/* The input mode (settings.txt: input_mode): the Auto resolution and the input classes that a mode takes (input_mode.c).
   The gates of the game and of the UI ask input_mode_accept; none copies its rule. */
#ifndef SNX_INPUT_MODE_H
#define SNX_INPUT_MODE_H

#ifdef __cplusplus
extern "C" {
#endif

/* the input_mode setting: Auto resolves to one of the two modes */
enum { INPUT_MODE_AUTO = 0, INPUT_MODE_KEYBOARD_MOUSE = 1, INPUT_MODE_CONTROLLER = 2 };
/* the classes of input that a gate asks about: the fingers and the engine's hotkeys work in every mode */
enum { INPUT_CLASS_KEY, INPUT_CLASS_MOUSE, INPUT_CLASS_GAMEPAD, INPUT_CLASS_FINGER, INPUT_CLASS_HOTKEY };

/* the setting's mode: Auto is Controller when a gamepad has a player slot, else Keyboard and mouse */
int input_mode_resolve(int setting, int pad_connected);
/* 1 when the mode takes the input class: the keys and the mouse for Keyboard and mouse, the gamepad for Controller,
   and the fingers and the hotkeys for both */
int input_mode_accept(int mode, int input_class);
/* 1 when the menu takes the input class: as input_mode_accept, but the engine menu and the software keyboard dialog
   take the keys and the mouse in both modes when no gamepad has a player slot, so the mode can be set back */
int input_mode_menu_accept(int mode, int input_class, int pad_connected);
/* the mode of this moment, resolved by the frontend after gamepad_scan and on a change of the setting; the frontend
   writes it and the frontend and the renderer read it, atomically */
int input_mode_current(void);
/* 1 when a gamepad has a player slot: the frontend updates it on a pad's add or remove and on a resolve, atomically */
int input_mode_pad_connected(void);

#ifdef __cplusplus
}
#endif

#endif
