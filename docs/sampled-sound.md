# Sampled sound that sounds right

How to play recordings (music, speech, effects) through the cart without
hiss, buzz, crackle or a flutter. Follow the steps in order. Each number
here matters, so don't change one without a reason.

The method was worked out on real consoles. YARG Rhythm 0.24.0 plays whole
songs with it, and that plugin's source is the working example:
https://github.com/LennonNZ/parrot-yarg/tree/v0.24.0 (MIT license).

## Which way to play it

| | Lists from the kit's kernel | The sample stream |
|---|---|---|
| Samples a second | about 5,950 | 10,749 |
| Good for | effects, drums, short speech, arcade sound boards | songs, long speech, anything where the sound matters most |
| Start from | `examples/samples` | YARG's `src/kernel.asm` and `src/main.c` |
| Picture a list | about 585 bytes | 704 bytes |
| Sound between lists | can be uneven by a few samples | none missing, all evenly spaced |

If a plugin already plays samples and they sound bad, look at "What you
hear" first. If the timing is the trouble, move to the stream.

## What you hear, and why

| You hear | The cause | The fix |
|---|---|---|
| A buzz or flutter about 60 times a second | a gap or a jump at the end of every list | rule 1 and rule 2 |
| Gritty, metallic sound, worst on cymbals and S sounds | the recording was brought to a lower rate without taking the high sound out first | step 1: use `tools/mksamples.py` |
| A steady hiss under quiet parts | the recording is too quiet, or it was dithered | step 1 |
| Crackle on loud parts | peaks cut off flat | step 1: its limiter |
| Hiss or static that follows the sound | levels taken from a formula, not from a real console | step 2: use `tools/mkpcmtable.py`'s table |
| The sound stutters when the picture is busy | the next list was late, so the console played the last one again | rule 3 |
| Right speed in the simulator, wrong pitch on the console | the rate was guessed | use 10749, or `RATE` from `examples/samples` |
| Silence, or a frozen picture, on the console only | a command number the kernel doesn't have in that part of the list | rule 5 |
| A click when it starts or stops | the level jumps | rule 6 |

## Step 1: make the samples on your computer

```sh
python3 tools/mksamples.py song.wav -o song.bin                 # music
python3 tools/mksamples.py speech.wav -o speech.bin --voicing tv    # speech, or a quiet recording
python3 tools/mksamples.py kick.wav snare.wav -o drums.h --name drum   # short effects, built in
```

It makes one byte a sample at 10,749 a second. Each byte is an index into
the table of step 2, and 128 is rest. For `examples/samples`' lists, add
`--rate 5950`.

- Start from the best recording you have: 16 bits, 44,100 or 48,000 a second.
- Don't pick every fourth sample or average a few to get the lower rate.
  That makes the gritty sound, and nothing later can take it out.
- Don't add dither, noise shaping or error feedback. On a real console all
  three sounded worse than plain rounding.
- Short effects can go in the plugin. A song goes on the SD card: read it
  into PSRAM before it plays, not while it plays.
- Only use recordings you have the right to use. Don't put them in a public
  repository otherwise.

A plugin that decodes audio on the cart (Ogg, MP3) must do the same work
itself: a windowed sinc resampler, then the loudness, then the limiter.
YARG's `conv_emit()` and `conv_finish_decode()` do that.

## Step 2: the level table

```sh
python3 tools/mkpcmtable.py > src/pcm_table.h
```

The sound chip has no DAC. Three tones parked at a period of 1 stay at the
level their volumes set, and the three added up make the levels. This table
has 256 even steps, from levels measured on a real console. Even steps
matter: it means you can mix by adding.

At the start, and again while it plays, park the tones and turn the noise
off: `81 00 A1 00 C1 00 FF`.

One sample is three bytes, tone 2 first:

```c
const uint16_t a = pcm_table[level];            // 0 to 255, 128 at rest
*p++ = (uint8_t)(0xD0 | (a & 15));              // tone 2
*p++ = (uint8_t)(0xB0 | (a >> 4 & 15));         // tone 1
*p++ = (uint8_t)(0x90 | a >> 8);                // tone 0
```

The table was made for that order. Another order adds noise.

`examples/samples` uses `tools/mkdac3.py`'s table (512 levels, tone 0
first). Don't mix the two: use a table with its own order and its own
samples.

## Step 3: the stream

1. Copy these from YARG 0.24.0 into your plugin: `src/kernel.asm`,
   `tools/bin2c.py`, `tools/patch-test-models.py` and
   `test/kernel_list_check.py`. Keep its license line.
2. Run `python3 tools/bin2c.py` (it needs sjasmplus). It writes
   `src/yargkernel.h`. Give `yargkernel_bin` and `YARGKERNEL_BIN_LEN` to
   `cvf_start()` in place of `gbkernel_bin` and `GBKERNEL_BIN_LEN`.
3. In CMakeLists.txt: `parrotcart_frames(YOUR_TARGET BACK_TO_BACK)`.
4. Teach `test/host/host.c` the stream, for the tests and the simulator.
   `tools/patch-test-models.py` was written for an older kit and stops with
   an error on this one. Open it and make the same changes by hand: each
   `r(old, new)` in it is one change, eight in all. The cost struct here has
   one more field, `now`, so add `pcm` after it.
5. Copy `build_pcm_list()`, `pcm_sample()`, `pcm_picture()` and `pcm_pump()`
   from its `src/main.c`, and what they use.

That kernel is an older copy of the kit's with the stream added. It doesn't
have `CONTROLLER2` or `DIALS`.

A list of the stream is these bytes and nothing else:

| Bytes | What |
|---|---|
| `0` | the blank part, empty |
| `4 176` | the stream, 176 slots |
| 176 times: 3 sound bytes, `lo`, `hi` with `$40` added, 4 bytes | a sample, and four bytes of the picture |
| 3 sound bytes | a sample (the console reports the stick and keypad) |
| 3 sound bytes, 2 bytes | a sample, and a tone parked again |
| 3 sound bytes, 3 pairs | a sample, and three writes for the Super Game Module's sound chip |
| 3 sound bytes | a sample (the console asks for the next list) |

That is 180 samples a list. Every one takes 333 cycles of the console's
clock, so there are 3,579,545 / 333 = 10,749 a second.

## The rules

1. **Every sample takes the same time.** Don't change an instruction in the
   kernel's stream without counting the slot's cycles again. All of them
   must be 333, or within 2.
2. **The next list starts at the sample after the last one's.** Keep one
   counter of samples. Add 180 when `cvf_publish()` says yes, and only then.
   Never work out where to start from the time or from the frame number.
3. **The next list must be ready in time.** A list lasts 16.7 ms. The
   console plays the last one again when the next isn't there. Call
   `pcm_pump()` in the main loop and also inside anything slow: drawing,
   decoding, reading the card.
4. **The samples are the clock.** Time the picture and the game by the
   sample counter, not the other way round.
5. **Command numbers differ in the two parts of a list.** In that kernel's
   second part
   1 is video, 2 is sound, 3 is the Super Game Module, 4 is the stream and 0
   is the end. In the blank part 3 sets a video register and 4 is the Super
   Game Module. The kernel drops the rest of a list at a number it doesn't
   know. `test/kernel_list_check.py` finds that, so run it.
   The kit's own kernel is different: a 3 in its second part ends the list
   and takes the next at once (docs/pal.md).
6. **Fade in, and end at rest.** Before the first list of the stream, the
   volumes are off, which is level 0. YARG brings the level up over 512
   samples. Send 128 when there's nothing to play. To stop, bring it down
   again before an ordinary list turns the volumes off.
7. **The three tones and the noise belong to the samples.** Anything else on
   that chip spoils them. Mix effects in as samples:

   ```c
   int v = (music[i] - 128) + (effect[j] - 128);    // add around the rest level
   int level = 128 + v;
   level = level < 0 ? 0 : level > 255 ? 255 : level;
   ```

   Leave room for it: with two loud sounds at once, halve each first.
   The Super Game Module's own chip is free for more music, but most
   consoles don't have one, so never rely on it.

## Check it

- `test/run.sh` and the simulator must report no list run again and no list
  that is cut short.
- Record the simulator (docs/simulator.md) and listen to it. If the
  recording is bad there, the samples are wrong: go back to step 1. If it's
  good there and bad on the console, it's the timing or the levels: rules 1
  to 3, then step 2.
- Then try it on a console, with a quiet passage, a loud one and a busy
  picture. Only a console shows the real levels.
