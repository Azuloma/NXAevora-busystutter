/* SPDX-License-Identifier: GPL-3.0-or-later
   Copyright 2026 the NXAevora contributors */
/* The input mode's pure rules (input_mode.h): the Auto resolution and the input classes that a mode takes. No SDL, so
   the host test links this file alone. */
#include "nx/runtime/platform/input_mode.h"

int input_mode_resolve(int setting, int pad_connected) {
    if (setting == INPUT_MODE_KEYBOARD_MOUSE || setting == INPUT_MODE_CONTROLLER) return setting;
    return pad_connected ? INPUT_MODE_CONTROLLER : INPUT_MODE_KEYBOARD_MOUSE;
}

int input_mode_accept(int mode, int input_class) {
    if (input_class == INPUT_CLASS_FINGER || input_class == INPUT_CLASS_HOTKEY) return 1;
    if (input_class == INPUT_CLASS_GAMEPAD) return mode == INPUT_MODE_CONTROLLER;
    return mode == INPUT_MODE_KEYBOARD_MOUSE; /* the keys and the mouse */
}

int input_mode_menu_accept(int mode, int input_class, int pad_connected) {
    if (input_class == INPUT_CLASS_KEY || input_class == INPUT_CLASS_MOUSE)
        return !pad_connected || input_mode_accept(mode, input_class); /* no pad: the menu keeps a way back */
    return input_mode_accept(mode, input_class);
}
