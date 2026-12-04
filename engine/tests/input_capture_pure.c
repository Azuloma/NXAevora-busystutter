/* SPDX-License-Identifier: GPL-3.0-or-later
   Copyright 2026 the NXAevora contributors */
/* The capture's pure rules (runtime/platform/input_capture.c): what one event is to a waiting key or gamepad capture. */
#include "nx/runtime/platform/input_capture.h"
#include <stdio.h>
#include <stdlib.h>

static void check(int ok, const char* what) {
    if (ok) return;
    fprintf(stderr, "input_capture: FAILED: %s\n", what);
    exit(1);
}

static int decide(int device, int kind) {
    InputCaptureEvent e = {0};
    e.device = device;
    e.kind = kind;
    e.control = -1;
    return input_capture_decide(&e);
}

int main(void) {
    InputCaptureEvent e = {0};
    e.control = -1;

    /* no capture: every event passes */
    check(decide(INPUT_CAPTURE_NONE, INPUT_CAPTURE_EVENT_KEY_DOWN) == INPUT_CAPTURE_PASS,
          "no capture passes a key");

    /* the keyboard: a key-down is taken, a repeat is held back, and Esc cancels */
    e.device = INPUT_CAPTURE_KEYBOARD;
    e.kind = INPUT_CAPTURE_EVENT_KEY_DOWN;
    check(input_capture_decide(&e) == INPUT_CAPTURE_TAKE_KEY, "keyboard takes a key-down");
    e.repeat = 1;
    check(input_capture_decide(&e) == INPUT_CAPTURE_CONSUME, "keyboard holds back a repeat");
    e.repeat = 0;
    e.escaped = 1;
    check(input_capture_decide(&e) == INPUT_CAPTURE_CANCEL, "Esc cancels the keyboard capture");
    e.escaped = 0;
    e.f2 = 1;
    check(input_capture_decide(&e) == INPUT_CAPTURE_PASS, "F2 keeps its function");
    e.f2 = 0;
    e.reserved = 1;
    check(input_capture_decide(&e) == INPUT_CAPTURE_CONSUME, "a reserved key is held back and not stored");
    e.reserved = 0;

    /* a gamepad event is not the keyboard capture's */
    check(decide(INPUT_CAPTURE_KEYBOARD, INPUT_CAPTURE_EVENT_PAD_BUTTON_DOWN) == INPUT_CAPTURE_PASS,
          "keyboard capture passes a pad button");

    /* the gamepad: a button-down is taken, Guide keeps its function, and a button with no control is held back */
    e.device = INPUT_CAPTURE_GAMEPAD;
    e.kind = INPUT_CAPTURE_EVENT_PAD_BUTTON_DOWN;
    e.control = 3;
    check(input_capture_decide(&e) == INPUT_CAPTURE_TAKE_CONTROL, "gamepad takes a button-down");
    e.control = -1;
    check(input_capture_decide(&e) == INPUT_CAPTURE_CONSUME, "a button with no control is held back");
    e.control = 3;
    e.guide = 1;
    check(input_capture_decide(&e) == INPUT_CAPTURE_PASS, "Guide keeps its function");
    e.guide = 0;

    /* the triggers: a rise past the threshold is taken, then a release goes to the menu */
    e.kind = INPUT_CAPTURE_EVENT_PAD_AXIS;
    e.trigger = 1;
    e.above = 1;
    e.was_above = 0;
    check(input_capture_decide(&e) == INPUT_CAPTURE_TAKE_CONTROL, "a trigger's rise is taken");
    e.was_above = 1;
    check(input_capture_decide(&e) == INPUT_CAPTURE_CONSUME, "a trigger already above is held back");
    e.above = 0;
    e.was_above = 1;
    check(input_capture_decide(&e) == INPUT_CAPTURE_PASS, "a trigger release goes to the menu");
    /* the sticks: a deflection is held back, a release inside the dead zone goes to the menu */
    e.trigger = 0;
    e.above = 1;
    e.was_above = 0;
    check(input_capture_decide(&e) == INPUT_CAPTURE_CONSUME, "a stick's deflection is held back");
    e.above = 0;
    check(input_capture_decide(&e) == INPUT_CAPTURE_PASS, "a stick release goes to the menu");

    /* a button up and the other device's events */
    check(decide(INPUT_CAPTURE_GAMEPAD, INPUT_CAPTURE_EVENT_PAD_END) == INPUT_CAPTURE_PASS,
          "a button up goes to the menu");
    check(decide(INPUT_CAPTURE_GAMEPAD, INPUT_CAPTURE_EVENT_KEY_DOWN) == INPUT_CAPTURE_PASS,
          "gamepad capture passes a key");

    /* Esc and a left click cancel either capture; F2 passes */
    e.device = INPUT_CAPTURE_GAMEPAD;
    e.kind = INPUT_CAPTURE_EVENT_KEY_DOWN;
    e.escaped = 1;
    check(input_capture_decide(&e) == INPUT_CAPTURE_CANCEL, "Esc cancels the gamepad capture");
    e.escaped = 0;
    e.f2 = 1;
    check(input_capture_decide(&e) == INPUT_CAPTURE_PASS, "F2 keeps its function in the gamepad capture");
    e.f2 = 0;
    e.kind = INPUT_CAPTURE_EVENT_MOUSE_DOWN;
    check(input_capture_decide(&e) == INPUT_CAPTURE_CANCEL, "a left click cancels the gamepad capture");
    return 0;
}
