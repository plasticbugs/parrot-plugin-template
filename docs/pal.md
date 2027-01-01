# PAL consoles

A PAL ColecoVision draws 50 pictures a second, not 60. Its Z80 and sound
chip run at the same clock as an NTSC one's, 3,579,545 Hz. So notes have
the same pitch, and only code that waits for the TV frame runs slower.

| | NTSC | PAL |
|---|---|---|
| TV frames a second | 59.92 | 50.16 |
| a frame | 59,736 Z80 cycles | 71,364 |
| of it the vertical blank | 15,960 | 27,588 |

The firmware and the `.CVP` are the same for both. There is no PAL build.

## What a plugin needs

| Your plugin | On a PAL console | What to do |
|---|---|---|
| uses the screen kernel and times things with `time_us_32()` | the right speed | nothing |
| counts TV frames to move things | 84% of the speed | go by `time_us_32()`, or use `cvpace.h` |
| a frame plugin with lists back to back (samples) | a gap after every list, unless they end with `3` | end those lists with `3`. `lib/arcade` does |
| a frame plugin that runs one frame of a game for each list | 84% of the speed, music too | `cvf_tv_t()` and `cvpace.h` |

A list written for an NTSC frame always fits a PAL one.

## Which TV it is

```c
#include "cvframes.h"

uint32_t t = cvf_tv_t();        // CVF_NTSC_T (59,736) or CVF_PAL_T (71,364)
if (cvf_tv_pal()) { ... }
```

The first call times a few frames the console starts, with the cart's own
clock. That takes about 60 ms, or 70 on PAL. Later calls answer at once.
Call it after `cvf_start()` and before the game's loop, while lists go out
one a frame or none has gone out yet. It keeps the console and the
watchdog served while it waits. If the frames come at any other rate, or
there is no console, the answer is NTSC.

A plugin that never calls it works as before.

## A game's 60 frames on a 50 Hz TV

`cvpace.h` says how many of the game's frames to run for each list. On
NTSC that is always 1. On PAL it is 1, and 2 about every fifth time.

```c
#include "cvpace.h"

static cvpace_t pace;
cvpace_start(&pace, cvf_tv_t());
uint32_t seen = cvf_frames();
for (;;) {
    cvf_task(time_us_32());
    uint32_t n = cvf_frames() - seen;
    if (!n) continue;
    seen += n;
    int run = cvpace_frames(&pace, n);
    while (run > 1) { game_frame_without_picture(); run--; }
    game_frame();
    // ... the picture and the sound into list[]
    while (!cvf_publish(list, len)) cvf_task(time_us_32());
}
```

- The cart does the same work each second as on NTSC, and builds fewer
  lists. If your game's frames take under 16.7 ms on average, they do on
  PAL too (testing.md, "Fast enough on the cart").
- Two frames can take longer than one TV frame. The loop above takes that
  in its stride: it starts the next frame at once and waits only when the
  last list hasn't been taken. Don't wait for `cvf_waiting()` before you
  run the game, or every long list costs a TV frame.
- When a game is too heavy, `cvpace_frames()` gives up the frames it
  can't make up, so the game slows down and doesn't stall. `pace.dropped`
  counts them.
- One list carries the sound of both frames. The simple way is to send
  what the chip should play after the last one. A note that starts and
  ends within one frame can then be lost, about one time in six.

## Lists back to back

A list of samples is a little longer than an NTSC frame, so the next one
follows it at once. A PAL frame is longer than the list, and a list that
ends with `0` waits for it: 3 ms of silence after each. End the second
part of such a list with `3` in place of `0`. On an NTSC console the
timing is the same with either, to the cycle. Plain lists keep the `0`,
because they need the vertical blank.

## Testing

- `PC_TV=pal` makes the models a PAL console, for `test/run.sh`, for one
  `run` line in it, or for a program `test/host/build.sh` made.
- `sim/run.sh mygame --pal` is a PAL console in the simulator.
- With `PC_TV=pal`, the scripts that use MAME run its PAL machine,
  `colecop`. It needs a BIOS of its own in `MAME_ROMPATH`, `colecop.zip`:
  8,192 bytes, CRC d393c0cc. The kit can't include it.
- `test/run.sh pal` runs the kit's own checks on both.

Then try it on a PAL console. MAME doesn't show what a TV does with the
picture.
