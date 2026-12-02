# lib/dips

An arcade board's DIP switches on a settings page of the plugin's own,
and kept on the card. Keypad 3 (or a USB pad's Home button) opens the
page in any arcade plugin that has it. The game stops, the screen shows
the switches by MAME's names, the stick picks one and changes it, and
fire or 3 goes back to the game. Keypad 0 puts back the factory's
settings.

The page is drawn in the cart's 8x8 font, never from the game's own test
screens, which are often too small to read once the picture is scaled to
the console. A game that keeps its settings in battery-backed RAM and
changes them in its own service mode (Robotron's CMOS) is another matter:
see "Settings kept in NVRAM" below.

| File | What |
|---|---|
| `dips.h`, `dips.c` | the table's types, the page's keys and lines, the file's bytes |
| `dipscard.h`, `dipscard.c` | `<set>.dip` on the card, beside the set |
| `dipsarc.h` | the page on lib/arcade's `arc_screen_t`, in `font8` (header only) |
| `test.c` | the smoke test (`lib/test.sh`) |
| `../../tools/mkdips.py` | the table, from `mame -listxml SET` |

## The table

`tools/mkdips.py` writes it from MAME, the version the plugin was
checked against:

```sh
tools/mkdips.py digdug --title "DIG DUG" -o src/digdug_dips.h
```

It keeps the switches a player would change (lives, bonus, difficulty,
demo sounds, the coins) and leaves out the ones the plugin decides or a
player shouldn't touch: Cabinet, Service Mode, Freeze, Flip Screen, Rack
Test and other cheats, Unused and Unknown, and MAME's video settings.
Those bits stay as the plugin sets them. `--hide` and `--show` change the
choice. The game's own switches come first, the coins' last.

Each setting keeps MAME's value and label, and MAME's conditions: Dig
Dug's Bonus Life reads differently with 5 lives, and the page follows.
Names are up to 11 characters and labels up to 17, in the font's
characters. The tool shortens long ones a step at a time ("Coins" COIN,
"Credits" CRED, "Every 70K" +70K), and stops with a list of what still
doesn't fit, for `--name "Allow Continue=CONTINUE"` or `--label`.

The values are MAME's port values, as the game reads its port. A plugin
that holds its switches as MAME's defaults (`dd_dswa = 0x99`) takes the
page's from `dips_port()`.

## The plugin's side

```cmake
target_sources(mygame PRIVATE ${PARROTCART_DIR}/lib/dips/dips.c ${PARROTCART_DIR}/lib/dips/dipscard.c)
```

A plugin that doesn't add them pays nothing. Both build with `-Os` on
their own (a `#pragma`), and in Dig Dug the page, its file and the table
came to 3.9 KB of the RAM: code 2.8 KB (with the plugin's own glue), the
table 1.1 KB, its state 20 bytes.

```c
#include "dips/dipsarc.h"               // (lib/arcade plugins; others draw with their own text function)
#include "dips/dipscard.h"
#include "digdug_dips.h"

static dips_t dips;

// at the start, with the set found and before the board starts
dips_init(&dips, &digdug_dips);
if (dips_load(&dips, &fs, set_folder, sector)) {
    dd_dswa = dips_port(&dips, 0, dd_dswa);
    dd_dswb = dips_port(&dips, 1, dd_dswb);
}

// once a list: the keys, then what to do
unsigned keys = (up ? DIPS_UP : 0) | (down ? DIPS_DOWN : 0) | (left ? DIPS_LEFT : 0) | (right ? DIPS_RIGHT : 0) |
                (fire ? DIPS_OK : 0) | (key == 3 || (buttons & GP_HOME) ? DIPS_KEY : 0) | (key == 0 ? DIPS_ZERO : 0);
switch (dips_step(&dips, keys)) {
case DIPS_GAME:                         // as before: the board, its list
    break;
case DIPS_OPENED:                       // the screen black, sprites off; then as DIPS_PAGE
    dips_arc_open(&screen);
case DIPS_PAGE:                         // the page and silence, in a plain list
    if (dips.dirty) dips_draw(&dips, dips_arc_text, &screen);
    send(arc_screen_plain_list(&screen, list, psg_off, arc_dac_silence(&dac, psg_off)));
    break;
case DIPS_SAME:                         // nothing changed: the game's whole picture again
    redraw_everything();
    break;
case DIPS_CHANGED:                      // kept on the card, the ports set, the board at power on
    dips_save(&dips, &fs, set_folder, sector);
    dd_dswa = dips_port(&dips, 0, dd_dswa);
    dd_dswb = dips_port(&dips, 1, dd_dswb);
    board_restart();                    // its NVRAM or EAROM kept
    break;
}
```

Use the same keys in every plugin, so the page works the same in all of
them. Keypad 3 is free in every arcade plugin of the cart's; 1, 2, * and
# are the game's, and 0 is the factory's settings on the page only. Read
3 from controller 2 as well if the plugin reads its keypad.

What a plugin writes itself:

- **Stopping the board.** While the page is up, the loop doesn't run the
  board, and its lists are plain ones with silence and no heal
  (`dips_arc_open()` sends the name tables again for that). A board counted in lists (`arcrun.h`) just waits; the late count
  (`arc_late_start()`) starts again when the page closes.
- **The picture back.** The page goes through the plugin's own screen,
  so the screen's copy of the console's tables stays right. When the page
  closes, the game has to draw its whole picture again: forget runs left
  as they were (`arc_black_t`), cells it thinks are drawn, sprites. Dig
  Dug's `ddcv_init()` does all of that.
- **A restart.** Most games read their switches once, at power on
  (Dig Dug, Pac-Man, Galaga, Donkey Kong, Dragon's Lair, checked in MAME),
  so a change starts the board again. The restart must keep the board's
  NVRAM or EAROM, and must not decode the graphics again where they were
  decoded in place (Dig Dug's `ddv_init()` turns its graphics in place:
  run twice, they come out garbled). A game that reads its switches as it
  runs can say so with `--live` (`DIPS_LIVE`) and carry on instead.
- **The folder.** `<set>.dip` goes where the set is: the folder of
  `cvsd_need(0)` (firmware 1.11 and later), else the plugin's old place.
  The same folder as `<set>.nv` ("High scores and settings" in
  `references/porting.md`).

## The file

`<set>.dip`, 16 bytes: `DIPS`, a version (1), the ports' count, the
ports (MAME's values), zeros, and a check byte. It's made the first time
the page changes something (`dips_save()`), so a card whose user never
opens the page gets no file. It's found with `fs_find()` and read and
written by its first cluster, without `fs_open()`, so a file the plugin keeps open for its NVRAM stays
open. A file that's wrong in any way is left alone and the game gets
MAME's defaults; only the bits the page shows are taken from it.

Making a file needs fsro's `fs_create()`, about 7.7 KB of code. A plugin
that already keeps a save it makes (`<set>.nv`) has it; one that doesn't
pays for it here. Reading needs only `fs_find()`, which lib/arcade has
already. A plugin short of RAM can build `dipscard.c` with
`DIPS_NO_CREATE`: it then writes only a `<set>.dip` that's on the card
already (16 bytes of anything; the page fills them in), and `dips_save()`
says false when there's none.

## Settings kept in NVRAM

Some boards keep their settings in battery-backed RAM, set in the game's
own service mode (Robotron's CMOS, Q*bert's and Cloak & Dagger's
options, Star Wars' X2212, which the DIP switches only seed when it's
new). For those the page's settings have to go into the plugin's NVRAM
image, at the game's own places and with the game's own check, before the
board starts. That's game by game; the table and the page are the same.

## How it was checked

`test.c` (`lib/test.sh`) checks the keys (open on a press, not on a key
held from the game, repeat, wrap, the factory's settings, closed with
fire or the key), a MAME condition, the page's lines (32 columns each,
the cursor, the "starts again" line), and the file (round trip, a bad
check, another port count, a hidden bit kept from MAME's default).

Dig Dug 0.1.6 is the first plugin with it. Its `test/run.sh digdug-dips`
opens the page in the console's model, sets 5 lives, closes it, and
finds `digdug.dip` on the card image with the board started again; a game
then has 5 lives (4 diggers in the margin). The same card again without
the page: 5 lives from the start. A card whose page was never opened
gets no file and 3 lives. `test/dd/compare.sh` with `DD_DSW="d9 24"`
runs its board with those switches beside MAME given the same through a
cfg file (`tools/mame-compare/mame-dump.sh -cfg`), frame by frame.
