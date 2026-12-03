/* SPDX-License-Identifier: GPL-3.0-or-later
   Copyright 2026 the NXAevora contributors */
/* The capture's pure rules (input_capture.h): what one event is to a waiting key or gamepad capture. No SDL, so the
   host test links this file alone. */
#include "nx/runtime/platform/input_capture.h"
#include <stddef.h>

int input_capture_decide(const InputCaptureEvent* e) {
    if (e == NULL || e->device == INPUT_CAPTURE_NONE) return INPUT_CAPTURE_PASS;
    /* a left click cancels either capture, and is consumed so that it cannot press a Bind button again */
    if (e->kind == INPUT_CAPTURE_EVENT_MOUSE_DOWN) return INPUT_CAPTURE_CANCEL;
    if (e->device == INPUT_CAPTURE_KEYBOARD) {
        if (e->kind != INPUT_CAPTURE_EVENT_KEY_DOWN) return INPUT_CAPTURE_PASS;
        if (e->repeat) return INPUT_CAPTURE_CONSUME;
        if (e->escaped) return INPUT_CAPTURE_CANCEL;
        if (e->f2) return INPUT_CAPTURE_PASS; /* the menu's hotkey, whose close ends the capture */
        if (e->reserved) return INPUT_CAPTURE_CONSUME; /* F1 to F12, Pause and Alt are not stored and do not act */
        return INPUT_CAPTURE_TAKE_KEY;
    }
    /* gamepad: Esc still cancels; the other keys, F2 included, are not its device and pass */
    if (e->kind == INPUT_CAPTURE_EVENT_KEY_DOWN) {
        if (e->escaped) return INPUT_CAPTURE_CANCEL;
        return INPUT_CAPTURE_PASS;
    }
    if (e->kind == INPUT_CAPTURE_EVENT_PAD_BUTTON_DOWN) {
        if (e->guide) return INPUT_CAPTURE_PASS; /* Home keeps its function, whose menu close ends the capture */
        if (e->control < 0) return INPUT_CAPTURE_CONSUME; /* a button with no control is not stored */
        return INPUT_CAPTURE_TAKE_CONTROL;
    }
    if (e->kind == INPUT_CAPTURE_EVENT_PAD_AXIS) {
        /* a release passes: a trigger at or below the threshold, a stick inside its dead zone */
        if (!e->above) return INPUT_CAPTURE_PASS;
        if (e->trigger && e->control >= 0 && !e->was_above) return INPUT_CAPTURE_TAKE_CONTROL;
        return INPUT_CAPTURE_CONSUME;
    }
    if (e->kind == INPUT_CAPTURE_EVENT_PAD_END) return INPUT_CAPTURE_PASS; /* a button up goes to the menu */
    return INPUT_CAPTURE_PASS;
}
