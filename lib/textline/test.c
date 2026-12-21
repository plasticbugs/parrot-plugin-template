// lib/textline's smoke test (the kit's own), run by lib/test.sh
#include <stdio.h>

#include "textline/textline.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)

static int key(textline_t *t, uint8_t usage, char ascii) {
    const cvkey_t k = {usage, 0, ascii, true};
    return tl_keyboard(t, &k);
}

int main(void) {
    textline_t t;
    char shown[80];
    // a start that is only partly allowed: kept up to the first that isn't
    tl_init(&t, NULL, 2, 8, "parrot test");
    CHECK(!strcmp(t.s, "PARROT") && t.len == 6 && t.at == 6, "start: %s %d", t.s, t.at);
    // the stick: a new place starts at A, up steps on, down steps back round to 9
    tl_input(&t, CVIN_UP, CVIN_UP, -1);
    CHECK(!strcmp(t.s, "PARROTA"), "up: %s", t.s);
    tl_input(&t, 0, 0, -1);
    tl_input(&t, CVIN_DOWN, CVIN_DOWN, -1);
    tl_input(&t, 0, 0, -1);
    tl_input(&t, CVIN_DOWN, CVIN_DOWN, -1);
    CHECK(!strcmp(t.s, "PARROT8"), "down twice (A, 9, 8): %s", t.s);
    // held: repeats after 20 steps, then every 4
    tl_input(&t, 0, 0, -1);
    tl_input(&t, CVIN_UP, CVIN_UP, -1);         // 8 -> 9
    for (int i = 0; i < 27; i++) tl_input(&t, 0, CVIN_UP, -1);
    CHECK(t.s[6] == 'C', "held up, round to A, B, C: %c", t.s[6]);
    tl_input(&t, 0, 0, -1);
    // the keypad: a digit at the cursor, * rubs out, and the text is full at 8
    tl_input(&t, CVIN_RIGHT, CVIN_RIGHT, -1);
    tl_input(&t, 0, 0, 4);
    CHECK(!strcmp(t.s, "PARROTC4") && t.at == 7, "keypad 4: %s at %d", t.s, t.at);
    CHECK(!tl_type(&t, '5'), "full at 8");
    tl_input(&t, 0, 0, CVIN_STAR);
    CHECK(!strcmp(t.s, "PARROTC") && t.at == 7, "star: %s at %d", t.s, t.at);
    // done: # or the left fire, once there are min characters; right fire gives up
    CHECK(tl_input(&t, 0, 0, CVIN_HASH) == TL_DONE && tl_input(&t, CVIN_FIRE_L, CVIN_FIRE_L, -1) == TL_DONE, "done");
    CHECK(tl_input(&t, CVIN_FIRE_R, CVIN_FIRE_R, -1) == TL_CANCEL, "cancel");
    tl_init(&t, NULL, 2, 8, "A");
    CHECK(tl_input(&t, 0, 0, CVIN_HASH) == TL_EDITING, "one character isn't a name");
    // a keyboard: small letters as capitals, nothing outside the set, the arrows, Enter, Escape
    tl_init(&t, NULL, 2, 8, NULL);
    key(&t, 0x05, 'b'); key(&t, 0x2C, ' '); key(&t, 0x1E, '1'); key(&t, 0x37, '.'); key(&t, 0x04, 'a');
    CHECK(!strcmp(t.s, "B1A"), "typed: %s", t.s);
    key(&t, 0x50, 0); key(&t, 0x50, 0); key(&t, 0x2A, 0);
    CHECK(!strcmp(t.s, "1A") && t.at == 0, "left left backspace: %s at %d", t.s, t.at);
    key(&t, 0x4C, 0);
    CHECK(!strcmp(t.s, "A"), "delete: %s", t.s);
    CHECK(key(&t, 0x28, 0) == TL_EDITING, "enter with too few");
    key(&t, 0x4D, 0); key(&t, 0x05, 'b');
    CHECK(key(&t, 0x28, 0) == TL_DONE && !strcmp(t.s, "AB") && key(&t, 0x29, 0) == TL_CANCEL, "end, enter, escape: %s", t.s);
    const cvkey_t ctrl = {0x04, CVKEY_CTRL, 'a', true}, up = {0x04, 0, 'a', false};
    tl_keyboard(&t, &ctrl); tl_keyboard(&t, &up);
    CHECK(!strcmp(t.s, "AB"), "ctrl and key up type nothing: %s", t.s);
    // a set with small letters and spaces keeps them
    tl_init(&t, "abc DEF", 0, 10, NULL);
    key(&t, 0x04, 'a'); key(&t, 0x2C, ' '); key(&t, 0x04, 'A'); key(&t, 0x07, 'd');
    CHECK(!strcmp(t.s, "a D"), "own set (A isn't in it, d is D): '%s'", t.s);
    // showing it, the cursor blinking
    tl_init(&t, NULL, 2, 8, "AB");
    tl_move(&t, -1);
    tl_show(&t, shown, sizeof shown, true);
    CHECK(!strcmp(shown, "A_"), "shown: %s", shown);
    tl_show(&t, shown, sizeof shown, false);
    CHECK(!strcmp(shown, "AB"), "shown, blink off: %s", shown);
    tl_show(&t, shown, 2, false);
    CHECK(!strcmp(shown, "A"), "shown in 2 bytes: %s", shown);
    printf(fails ? "lib/textline: %d FAILED\n" : "lib/textline: ok\n", fails);
    return fails != 0;
}
