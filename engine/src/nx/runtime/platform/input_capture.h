/* SPDX-License-Identifier: GPL-3.0-or-later
   Copyright 2026 the NXAevora contributors */
/* The capture's pure rules (input_capture.c): what one event is to a waiting key or gamepad capture. No SDL, so the
   host test links this file alone. The backend (backend/sdl3.c) calls it for each event; none copies its rule. */
#ifndef SNX_INPUT_CAPTURE_H
#define SNX_INPUT_CAPTURE_H

#ifdef __cplusplus
extern "C" {
#endif

/* the device of a capture: one at a time */
enum { INPUT_CAPTURE_NONE, INPUT_CAPTURE_KEYBOARD, INPUT_CAPTURE_GAMEPAD };
/* what one event is */
enum {
    INPUT_CAPTURE_EVENT_OTHER,
    INPUT_CAPTURE_EVENT_KEY_DOWN,
    INPUT_CAPTURE_EVENT_MOUSE_DOWN,
    INPUT_CAPTURE_EVENT_PAD_BUTTON_DOWN,
    INPUT_CAPTURE_EVENT_PAD_AXIS,
    INPUT_CAPTURE_EVENT_PAD_END
};
/* what the capture does with the event */
enum {
    INPUT_CAPTURE_PASS,         /* the menu and the game get it */
    INPUT_CAPTURE_CONSUME,      /* it goes no further, and the capture waits */
    INPUT_CAPTURE_TAKE_KEY,     /* the key is the capture's */
    INPUT_CAPTURE_TAKE_CONTROL, /* the control is the capture's */
    INPUT_CAPTURE_CANCEL        /* the capture ends with no key or control */
};

/* one event: device and kind, Esc, a reserved key, a repeat, F2, Guide, the control of a button or an axis (-1 for
   none), an axis's state past its threshold (a trigger's, or a stick's outside its dead zone), and a trigger's state
   before it */
typedef struct {
    int device;
    int kind;
    int escaped;
    int reserved;
    int repeat;
    int f2;
    int guide;
    int control;
    int trigger;
    int above;
    int was_above;
} InputCaptureEvent;

/* What the capture does with one event. A waiting keyboard capture takes a key-down (a reserved key is held back, not
   stored), and Esc or a left click cancels it. A waiting gamepad capture takes a button-down and a trigger's rise and
   lets a button up and an axis release pass to the menu; Esc or a left click cancels it; Guide and F2 keep their
   function. The events of the other device pass. */
int input_capture_decide(const InputCaptureEvent* event);

#ifdef __cplusplus
}
#endif

#endif
