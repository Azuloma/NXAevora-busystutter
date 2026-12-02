/* SPDX-License-Identifier: GPL-3.0-or-later
   Copyright 2026 the NXAevora contributors */
/* The input mode's pure rules (runtime/platform/input_mode.c): the Auto resolution and the input that each mode takes. */
#include "nx/runtime/platform/input_mode.h"
#include <stdio.h>
#include <stdlib.h>

static void check(int ok, const char* what) {
    if (ok) return;
    fprintf(stderr, "input_mode: FAILED: %s\n", what);
    exit(1);
}

int main(void) {
    /* Auto: a gamepad with a player slot is Controller, none is Keyboard and mouse */
    check(input_mode_resolve(INPUT_MODE_AUTO, 1) == INPUT_MODE_CONTROLLER, "Auto with a pad");
    check(input_mode_resolve(INPUT_MODE_AUTO, 0) == INPUT_MODE_KEYBOARD_MOUSE, "Auto without a pad");
    /* a picked mode stays, whatever the pads */
    check(input_mode_resolve(INPUT_MODE_KEYBOARD_MOUSE, 1) == INPUT_MODE_KEYBOARD_MOUSE, "keyboard with a pad");
    check(input_mode_resolve(INPUT_MODE_CONTROLLER, 0) == INPUT_MODE_CONTROLLER, "controller without a pad");

    /* the keyboard and mouse mode: the keys and the mouse, not the gamepad */
    check(input_mode_accept(INPUT_MODE_KEYBOARD_MOUSE, INPUT_CLASS_KEY), "keyboard takes a key");
    check(input_mode_accept(INPUT_MODE_KEYBOARD_MOUSE, INPUT_CLASS_MOUSE), "keyboard takes the mouse");
    check(!input_mode_accept(INPUT_MODE_KEYBOARD_MOUSE, INPUT_CLASS_GAMEPAD), "keyboard refuses a pad");

    /* the controller mode: the gamepad, not the keys or the mouse */
    check(!input_mode_accept(INPUT_MODE_CONTROLLER, INPUT_CLASS_KEY), "controller refuses a key");
    check(!input_mode_accept(INPUT_MODE_CONTROLLER, INPUT_CLASS_MOUSE), "controller refuses the mouse");
    check(input_mode_accept(INPUT_MODE_CONTROLLER, INPUT_CLASS_GAMEPAD), "controller takes a pad");

    /* the menu takes the keys and the mouse when no gamepad has a player slot, so the mode can be set back */
    check(input_mode_menu_accept(INPUT_MODE_CONTROLLER, INPUT_CLASS_KEY, 0) == 1, "menu takes a key with no pad");
    check(input_mode_menu_accept(INPUT_MODE_CONTROLLER, INPUT_CLASS_KEY, 1) == 0, "menu refuses a key with a pad");
    check(input_mode_menu_accept(INPUT_MODE_CONTROLLER, INPUT_CLASS_MOUSE, 0) == 1, "menu takes the mouse with no pad");
    check(input_mode_menu_accept(INPUT_MODE_CONTROLLER, INPUT_CLASS_MOUSE, 1) == 0, "menu refuses the mouse with a pad");
    check(input_mode_menu_accept(INPUT_MODE_KEYBOARD_MOUSE, INPUT_CLASS_GAMEPAD, 0) == 0,
          "menu refuses a pad with no pad");
    check(input_mode_menu_accept(INPUT_MODE_KEYBOARD_MOUSE, INPUT_CLASS_GAMEPAD, 1) == 0,
          "menu refuses a pad with a pad");
    check(input_mode_menu_accept(INPUT_MODE_CONTROLLER, INPUT_CLASS_HOTKEY, 0) == 1, "menu takes a hotkey");

    /* the fingers and the engine's hotkeys work in both modes */
    check(input_mode_accept(INPUT_MODE_KEYBOARD_MOUSE, INPUT_CLASS_FINGER), "keyboard takes a finger");
    check(input_mode_accept(INPUT_MODE_CONTROLLER, INPUT_CLASS_FINGER), "controller takes a finger");
    check(input_mode_accept(INPUT_MODE_KEYBOARD_MOUSE, INPUT_CLASS_HOTKEY), "keyboard takes a hotkey");
    check(input_mode_accept(INPUT_MODE_CONTROLLER, INPUT_CLASS_HOTKEY), "controller takes a hotkey");
    return 0;
}
