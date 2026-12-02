// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 the NXAevora contributors
// The software keyboard's pure rules (src/nx/gpu/vk/engine_keyboard.cpp): the
// key grid of the mockup's layers, the line edit and its UTF-16 unit limit, the
// least of OK and the password mask. Each expected value comes from the mockup's
// layer table or a hand count, not from the code under test.

#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "nx/gpu/vk/engine_keyboard.h"

namespace {

void Check(bool ok, const char* what) {
    if (ok) return;
    std::fprintf(stderr, "FAIL: %s\n", what);
    std::exit(1);
}

void CheckText(const EngineKeyboardState& state, const char* expected, const char* what) {
    Check(std::strcmp(state.text, expected) == 0, what);
}

void CheckGrid() {
    // The mockup's layers, written here: the test does not read the code's tables.
    static const char* const letters[kEngineKeyboardGridRows] = {
        "1234567890", "qwertyuiop", "asdfghjkl-", "zxcvbnm,.?"};
    static const char* const symbols[kEngineKeyboardGridRows] = {
        "1234567890", "@#$%&*()!+", "-_=[]{}<>/", "\\|;:'\",.?/"};
    for (int row = 0; row < kEngineKeyboardGridRows; ++row) {
        for (int col = 0; col < kEngineKeyboardGridCols; ++col) {
            Check(EngineKeyboardGridKey(kEngineKeyboardLayerLetters, false, row, col) ==
                      letters[row][col],
                  "the letter layer");
            Check(EngineKeyboardGridKey(kEngineKeyboardLayerSymbols, false, row, col) ==
                      symbols[row][col],
                  "the symbol layer");
        }
    }

    // Shift changes only the lower-case letters; the digits stay.
    Check(EngineKeyboardGridKey(kEngineKeyboardLayerLetters, true, 1, 0) == 'Q', "shift q");
    Check(EngineKeyboardGridKey(kEngineKeyboardLayerLetters, true, 2, 0) == 'A', "shift a");
    Check(EngineKeyboardGridKey(kEngineKeyboardLayerLetters, true, 0, 0) == '1', "shift keeps a digit");
    Check(EngineKeyboardGridKey(kEngineKeyboardLayerSymbols, true, 1, 1) == '#',
          "shift keeps a symbol");

    // The layer switch flips between letters and symbols.
    Check(EngineKeyboardToggleLayer(kEngineKeyboardLayerLetters) == kEngineKeyboardLayerSymbols,
          "letters switch to symbols");
    Check(EngineKeyboardToggleLayer(kEngineKeyboardLayerSymbols) == kEngineKeyboardLayerLetters,
          "symbols switch to letters");
    Check(EngineKeyboardToggleShift(false) && !EngineKeyboardToggleShift(true), "shift flips");

    // The number pad is 3 by 4, from the mockup.
    static const char* const numbers[kEngineKeyboardNumberRows] = {"123", "456", "789", ".0-"};
    for (int row = 0; row < kEngineKeyboardNumberRows; ++row) {
        for (int col = 0; col < kEngineKeyboardNumberCols; ++col) {
            Check(EngineKeyboardNumberKey(row, col) == numbers[row][col], "the number pad");
        }
    }

    // A position outside a grid has no key.
    Check(EngineKeyboardGridKey(kEngineKeyboardLayerLetters, false, 4, 0) == 0,
          "a row past the grid has no key");
    Check(EngineKeyboardNumberKey(0, 3) == 0, "a column past the pad has no key");
}

void CheckAccepts() {
    // The outside input (the physical keys, a paste, the gamepad's Space) goes through one rule.
    Check(EngineKeyboardAccepts(false, 'a'), "text mode takes a letter");
    Check(EngineKeyboardAccepts(false, 0x3042u), "text mode takes a non-ASCII character");
    Check(!EngineKeyboardAccepts(false, '\n'), "text mode refuses a control");
    Check(!EngineKeyboardAccepts(false, 0x7Fu), "text mode refuses delete");
    Check(EngineKeyboardAccepts(true, '7'), "number mode takes a digit");
    Check(!EngineKeyboardAccepts(true, 'a'), "number mode refuses a letter");
    Check(!EngineKeyboardAccepts(true, '.'), "number mode refuses a dot from the keyboard");
    Check(!EngineKeyboardAccepts(true, 0x3042u), "number mode refuses a non-ASCII character");
}

void CheckEdit() {
    EngineKeyboardState state{};

    // An ASCII insert goes in at the cursor, not at the end.
    EngineKeyboardReset(state, "ab", 8);
    state.cursor = 1;
    Check(EngineKeyboardInsert(state, 'X', 8), "an ASCII insert is taken");
    CheckText(state, "aXb", "the ASCII insert is at the cursor");
    Check(state.cursor == 2, "the cursor follows the ASCII insert");

    // A multi-byte character (U+3042, three bytes) is one unit.
    EngineKeyboardReset(state, "a", 8);
    Check(EngineKeyboardInsert(state, 0x3042u, 8), "a multi-byte insert is taken");
    CheckText(state, "a\xE3\x81\x82", "the multi-byte insert is whole");
    Check(EngineKeyboardUnits(state.text) == 2, "the multi-byte character is one UTF-16 unit");

    // Backspace takes a whole character.
    Check(EngineKeyboardBackspace(state), "backspace takes the last character");
    CheckText(state, "a", "backspace keeps the ASCII character");

    // The cursor steps over a whole multi-byte character.
    EngineKeyboardReset(state, "a\xE3\x81\x82", 8);
    state.cursor = 4;
    EngineKeyboardMoveLeft(state);
    Check(state.cursor == 1, "the left cursor stops at the multi-byte boundary");
    EngineKeyboardMoveRight(state);
    Check(state.cursor == 4, "the right cursor steps over the multi-byte character");

    // A character past the BMP counts two units, and the max cuts a whole character.
    EngineKeyboardReset(state, "", 2);
    Check(EngineKeyboardInsert(state, 0x1F600u, 2), "the non-BMP character fits two units");
    CheckText(state, "\xF0\x9F\x98\x80", "the non-BMP character is whole");
    Check(!EngineKeyboardInsert(state, 'a', 2), "the max refuses the third unit");

    // A non-BMP character needs two units, so one free unit is not enough.
    EngineKeyboardReset(state, "", 1);
    Check(!EngineKeyboardInsert(state, 0x1F600u, 1), "the non-BMP character is refused within one unit");
    EngineKeyboardReset(state, "a", 2);
    Check(!EngineKeyboardInsert(state, 0x1F600u, 2),
          "the non-BMP character is refused when one unit of two is used");

    EngineKeyboardReset(state, "", 3);
    Check(EngineKeyboardInsertText(state, "ab\xF0\x9F\x98\x80", 3),
          "the paste takes the ASCII characters");
    CheckText(state, "ab", "the paste is cut at the whole non-BMP character");

    // A cut sequence at the end and a stray continuation byte are skipped, not inserted.
    EngineKeyboardReset(state, "", 8);
    Check(EngineKeyboardInsertText(state, "\xE3\x81\x82\x80\xE3\x81", 8),
          "the paste takes the complete character");
    CheckText(state, "\xE3\x81\x82", "the paste skips the stray continuation and the cut sequence");

    // The least of OK is in UTF-16 units.
    EngineKeyboardReset(state, "ab", 8);
    Check(!EngineKeyboardMinMet(state, 3), "two units are below a least of three");
    Check(EngineKeyboardInsert(state, 'c', 8), "the third character is taken");
    Check(EngineKeyboardMinMet(state, 3), "three units meet a least of three");
    Check(EngineKeyboardMinMet(state, 0), "no least is always met");

    // The initial text uses the same rule as a paste: invalid bytes are skipped.
    EngineKeyboardReset(state, "\xE3\x81\x82\x80\xE3\x81", 8);
    CheckText(state, "\xE3\x81\x82", "the reset skips the stray continuation and the cut sequence");

    // A control character is refused.
    EngineKeyboardReset(state, "", 8);
    Check(!EngineKeyboardInsert(state, '\n', 8), "a control character is refused");
    Check(EngineKeyboardCount(state.text) == 0, "the refused control changes nothing");
}

} // namespace

int main() {
    CheckGrid();
    CheckAccepts();
    CheckEdit();
    std::puts("engine_keyboard: ok");
    return 0;
}
