// textline.h -- one line of text typed in: a player's name, a server's
// address, a search. It takes what the user has:
//
//   - the console's stick: up and down step the character at the cursor
//     through the allowed ones (held, it repeats), left and right move the
//     cursor, so a name can be spelled with the stick alone
//   - the keypad: 0-9 type that digit, * rubs out the one before the cursor
//   - a USB keyboard: its letters, digits and the rest type, Backspace and
//     Delete rub out, the arrows and Home and End move, Enter is done and
//     Escape gives up
//   - the left fire button (or #) is done, the right one gives up
//
//   static textline_t name;
//   tl_init(&name, TL_NAME_CHARS, 2, 8, "PLAYER");      // FujiNet's name: 2 to 8 of A-Z, 0-9
//   once a step (50 times a second):
//   int r = tl_input(&name, cvin_pressed(&in), in.held, cvin_key(&in));
//   cvkey_t k;
//   while (cvusb_key(&k)) r = tl_keyboard(&name, &k);      // (KEYBOARD only)
//   if (r == TL_DONE) ... name.s, name.len
//   if (r == TL_CANCEL) ...
//   tl_show(&name, row_text, sizeof row_text, blink);     // "PLAY_ER" with the cursor
//
// The text keeps only the allowed characters (set), with a-z typed as A-Z
// when the set has no small letters. Done counts only with min characters
// or more (tl_ok()). Header only: include it in one C file or several.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "cvinput.h"
#include "cvusb_keys.h"

#define TL_MAX 64                           // the longest text
#define TL_NAME_CHARS "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789"
#define TL_TEXT_CHARS " ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.,:;!?'-_/()#&+*"

enum { TL_EDITING = 0, TL_DONE = 1, TL_CANCEL = 2 };

typedef struct {
    char s[TL_MAX + 1];                     // the text, ending with a 0
    int len, at;                            // its length, and the cursor: 0 to len (never past max - 1)
    int min, max;
    const char *set;                        // the allowed characters, in the stick's order
    int held;                               // steps the stick has been held up or down
} textline_t;

// the character's place in the set, or -1
static inline int tl_find(const textline_t *t, char c) {
    const char *p = c ? strchr(t->set, c) : NULL;
    return p ? (int)(p - t->set) : -1;
}

// c as the set has it: a-z as A-Z when the set has no small letters; 0 if not allowed
static inline char tl_char(const textline_t *t, char c) {
    if (c >= 'a' && c <= 'z' && tl_find(t, c) < 0) c = (char)(c - 32);
    return tl_find(t, c) >= 0 ? c : 0;
}

static inline void tl_fix(textline_t *t) {
    if (t->at > t->len) t->at = t->len;
    if (t->at > t->max - 1) t->at = t->max - 1;
    if (t->at < 0) t->at = 0;
    t->s[t->len] = 0;
}

// set (NULL: TL_NAME_CHARS), min and max characters (max up to TL_MAX), and
// the text to start from (NULL: none): kept as far as it is allowed
static inline void tl_init(textline_t *t, const char *set, int min, int max, const char *start) {
    memset(t, 0, sizeof *t);
    t->set = set ? set : TL_NAME_CHARS;
    t->max = max < 1 ? 1 : max > TL_MAX ? TL_MAX : max;
    t->min = min < 0 ? 0 : min > t->max ? t->max : min;
    for (int i = 0; start && start[i] && t->len < t->max; i++) {
        const char c = tl_char(t, start[i]);
        if (!c) break;
        t->s[t->len++] = c;
    }
    t->at = t->len;
    tl_fix(t);
}

static inline bool tl_ok(const textline_t *t) { return t->len >= t->min && t->len <= t->max; }

// c in at the cursor (a keyboard's, a keypad digit): false if it isn't
// allowed or the text is full
static inline bool tl_type(textline_t *t, char c) {
    c = tl_char(t, c);
    if (!c || t->len >= t->max) return false;
    memmove(t->s + t->at + 1, t->s + t->at, (size_t)(t->len - t->at));
    t->s[t->at++] = c;
    t->len++;
    tl_fix(t);
    return true;
}

// Backspace: the one before the cursor goes (or, with the cursor on the
// last place of a full text, the one there)
static inline void tl_back(textline_t *t) {
    if (t->at == t->len - 1 && t->len == t->max && t->at > 0 && t->len) {
        t->len--;
    } else if (t->at > 0) {
        memmove(t->s + t->at - 1, t->s + t->at, (size_t)(t->len - t->at));
        t->at--;
        t->len--;
    }
    tl_fix(t);
}

// Delete: the one at the cursor goes
static inline void tl_delete(textline_t *t) {
    if (t->at >= t->len) return;
    memmove(t->s + t->at, t->s + t->at + 1, (size_t)(t->len - t->at - 1));
    t->len--;
    tl_fix(t);
}

static inline void tl_move(textline_t *t, int dir) {
    t->at += dir;
    tl_fix(t);
}

// The stick: the character at the cursor one on through the set (dir +1)
// or back (-1). At the empty place after the text, a new one starts: the
// set's first (or last, going back).
static inline void tl_step(textline_t *t, int dir) {
    const int n = (int)strlen(t->set);
    if (t->at == t->len) {
        if (t->len >= t->max || !n) return;
        t->s[t->len++] = t->set[dir > 0 ? 0 : n - 1];
    } else {
        const int k = tl_find(t, t->s[t->at]);
        t->s[t->at] = t->set[((k < 0 ? 0 : k) + (dir > 0 ? 1 : n - 1)) % n];
    }
    tl_fix(t);
}

// The console's controller (and pad 1, through cvinput.h), once a step:
// pressed and key as cvin_pressed() and cvin_key() give them, held as in.held.
// TL_DONE (left fire or #, with tl_ok()), TL_CANCEL (right fire), or
// TL_EDITING.
static inline int tl_input(textline_t *t, uint8_t pressed, uint8_t held, int key) {
    const int ud = held & CVIN_UP ? 1 : held & CVIN_DOWN ? -1 : 0;
    if (!ud) t->held = 0;
    else if (pressed & (CVIN_UP | CVIN_DOWN)) {
        t->held = 1;
        tl_step(t, ud);
    } else if (++t->held >= 20 && t->held % 4 == 0) {
        tl_step(t, ud);                     // held: on again after 0.4 s, then 12 a second
    }
    if (pressed & CVIN_LEFT) tl_move(t, -1);
    if (pressed & CVIN_RIGHT) tl_move(t, 1);
    if (key >= 0 && key <= 9) tl_type(t, (char)('0' + key));
    if (key == CVIN_STAR) tl_back(t);
    if (pressed & CVIN_FIRE_R) return TL_CANCEL;
    if (((pressed & CVIN_FIRE_L) || key == CVIN_HASH) && tl_ok(t)) return TL_DONE;
    return TL_EDITING;
}

// A USB keyboard's key (cvusb_key()), each one in turn: TL_DONE (Enter,
// with tl_ok()), TL_CANCEL (Escape) or TL_EDITING
static inline int tl_keyboard(textline_t *t, const cvkey_t *k) {
    if (!k->down) return TL_EDITING;
    switch (k->usage) {
    case 0x28: case 0x58: return tl_ok(t) ? TL_DONE : TL_EDITING;     // Enter, the keypad's Enter
    case 0x29: return TL_CANCEL;                                       // Escape
    case 0x2A: tl_back(t); return TL_EDITING;                          // Backspace
    case 0x4C: tl_delete(t); return TL_EDITING;                        // Delete
    case 0x4F: tl_move(t, 1); return TL_EDITING;                       // Right
    case 0x50: tl_move(t, -1); return TL_EDITING;                      // Left
    case 0x4A: tl_move(t, -TL_MAX); return TL_EDITING;                 // Home
    case 0x4D: tl_move(t, TL_MAX); return TL_EDITING;                  // End
    }
    if (!(k->mods & (CVKEY_CTRL | CVKEY_ALT | CVKEY_GUI)) && k->ascii >= ' ') tl_type(t, k->ascii);
    return TL_EDITING;
}

// The text to show, size bytes at most with its 0: the cursor's place is
// '_' when blink is on (say, half of each second) and the text otherwise.
static inline void tl_show(const textline_t *t, char *out, int size, bool blink) {
    int n = 0;
    for (int i = 0; i <= t->len && n < size - 1; i++) {
        if (i == t->at && blink) out[n++] = '_';
        else if (i < t->len) out[n++] = t->s[i];
    }
    out[n] = 0;
}
