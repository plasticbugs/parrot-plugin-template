# lib/ay8910

The General Instrument AY-3-8910 and the Yamaha YM2149, as MAME 0.288
makes them, for any number of chips. It has the three tones, the noise,
the envelope (16 steps on an AY, 32 on a YM), MAME's output tables
(normalized, raw, the single output of the three tied together, and the
output as a resistance), the two ports with their callbacks, and reads
masked as MAME masks them. A board's writes are queued with the tick
they are heard at, and the sound is made from the queue later, a whole
list at a time, without losing a sample's worth of MAME's output.

| File | What |
|---|---|
| `ay8910.h` | the API, with an example |
| `ay8910.c` | the chips |
| `test.c` | the test: the tables against MAME's code, runs against ticks, and random streams against a tick-by-tick model of MAME's loop |
| `proof/aytap.lua` | MAME's side of the proof: each AY write logged with its time, and each AY's stream saved |
| `proof/replay.c` | the lib's side: the writes replayed, each sample and each run compared with MAME's |
| `proof/compare.sh` | the two together, for Jungle King, Popeye or Time Pilot |
| `proof/tpaycmp.c` | the lib beside the Time Pilot plugin's own AY code |
| `proof/bench.c` | the cost on the cart, for `tools/armcount` |

## Where it came from

- MAME 0.288: `src/devices/sound/ay8910.cpp` and `ay8910.h`, by
  Couriersud. BSD-3-Clause. The files keep MAME's license and
  copyright-holders lines, and `LICENSE` has the text.
- The Time Pilot plugin's `src/tpay.c` (`parrot-plugin-timeplt`), which
  ran two AYs with three outputs each and no envelope. This is that code
  made general: any number of chips, each an AY or a YM, every output
  table, the envelope, the ports and the reads.

Not here: the AY8930's expanded mode, the AY8914's register layout and
MAME's `AY8910_DISCRETE_OUTPUT` table (in 0.288 that flag changes
nothing, so it is taken as plain raw levels). For an AY-3-8912 or 8913,
clear `mask_reads` if its reads should come back unmasked, as MAME's do.

## Using it

```c
#include "ay8910/ay8910.h"

static ay8910_t ay;

static void ay_port_w(void *user, int port, uint8_t v) { /* port A (0) or B (1) as an output */ }
static uint8_t ay_port_r(void *user, int port) { return 0xff; }

void board_start(void) {
    ay8910_config_t cfg = {0};
    cfg.clock = 1789772;                // the clock pin, Hz
    cfg.type = AY8910_AY;               // or AY8910_YM
    cfg.flags = AY8910_LEGACY_OUTPUT;   // MAME's set_flags (its default)
    cfg.port_w = ay_port_w;             // may be NULL
    cfg.port_r = ay_port_r;             // may be NULL
    ay8910_init(&ay, &cfg);             // the tables, then a reset at tick 0
}

// the CPU's handlers
void ay_address_w(uint8_t v) { ay8910_address_w(&ay, v); }
void ay_data_w(uint8_t v) { ay8910_data_w(&ay, ay_tick(), v); }   // ay_tick(): below
uint8_t ay_data_r(void) { return ay8910_data_r(&ay); }

// later, when the cart wants sound: the next n ticks
float sum[3] = {0, 0, 0};
ay8910_run(&ay, n, sum);                // sum[i] / n is output i's mean
```

`ay8910_outputs(&ay)` says how many outputs a chip has: 3, or 1 with
`AY8910_SINGLE_OUTPUT`. A chip ticks `ay.rate` times a second: its clock
over 8, or over 16 for a YM with `YM2149_PIN26_LOW`.

What `ay8910.h` has:

- `ay8910_init(c, cfg)`: a chip. The board owns the `ay8910_t`.
- `ay8910_address_w`, `ay8910_data_w(c, tick, v)`, `ay8910_data_r`: the
  CPU's side, through the latch. `ay8910_write(c, tick, reg, v)` and
  `ay8910_read(c, reg)` skip the latch.
- `ay8910_reset(c, tick)`: MAME's `device_reset`.
- `ay8910_run(c, n, sum)`: adds each output's sum over the next n ticks
  to `sum`. It is exactly what n calls of `ay8910_tick` would add up,
  made in a few steps.
- `ay8910_tick(c, out)`: one tick, as MAME's loop makes it. For tests.
- `ay8910_queued(c)`: the writes not yet made into sound. `c->qmax` is
  the most there have been, and `c->early` counts writes made early
  because the queue was full.
- `ay8910_rc_k(r, c, rate)`: an RC low-pass's coefficient, as MAME's
  `filter_rc` works it out, for `y += (x - y) * k`.

### What MAME does, and the lib with it

- A register write takes effect on the bus at once: reads, the ports
  and their callbacks see it straight away. The sound hears it at its
  tick. Only a write that changes a register goes in the queue, except
  register 13 (the envelope's shape), which restarts the envelope each
  time.
- Writing register 7 calls `port_w` with 0xff for a port that turns
  into an input. Writing a port while it is an output calls `port_w`
  with the value. Reading a port always calls `port_r`.
- `set_flags` replaces MAME's default flags. So a driver that sets
  `AY8910_SINGLE_OUTPUT` alone has raw levels, not normalized ones, as
  Jungle King's sound board has.
- With `AY8910_SINGLE_OUTPUT` on an AY, give `cfg.table3d`
  (`AY8910_TABLE3D_N` floats, 19 KB). Chips with the same flags and
  load can share one. Without it each level is worked out in doubles as
  it is needed, which is slower. A YM's single output is always worked
  out that way.
- `ay8910_reset` resets the bus at once and the sound at its tick.
  MAME doesn't bring the stream up to date first, so a reset takes
  effect back where the stream last got to (below).
- The noise is skipped while nothing hears it and caught up in one step
  when something does, so a game that never uses it pays almost
  nothing for it.

### The write's tick, with lib/sched

MAME makes a chip's samples when something brings its stream up to
date: a write that changes a register (or register 13), a change of an
output's gain, and the sound manager's update every 20 ms. The stream
is then made up to and including the sample at that moment,
`floor(time * rate)`, and a write is heard from the next sample. A write
from a CPU whose local time is behind the stream (its timeslice cut
short, or another CPU brought the stream on) is heard from where the
stream is. So the board keeps where each stream has got to:

```c
static uint64_t ay_made;                // MAME's stream: the next sample it makes

static void ay_update(void) {           // the stream brought up to date now
    uint64_t t = sched_ticks(sched_now(), ay.rate) + 1;
    if (t > ay_made) ay_made = t;
}

void ay_data_w(uint8_t v) {
    if (ay.active && (ay.latch == 13 || ay.regs[ay.latch] != v)) ay_update();
    ay8910_data_w(&ay, ay_made, v);
}
// and: ay_update() from a 50 Hz timer started at power on (the sound
// manager's), and from any set_output_gain that changes a gain;
// ay8910_reset(&ay, ay_made) for a reset (no update first)
```

The queue holds 128 writes a chip. Time Pilot's busiest frame had 43
for its two chips and Jungle King's 21 for its four, so making sound
once a list is plenty. A board that writes more often than that between
calls of `ay8910_run` should make sound more often, or watch `early`.

### The cart's samples

The cart plays samples through the console's DAC, 100 a list (5,962 a
second). Each sample is the mean of a few runs (bins), each output's
mean taken through its route's gain and the board's filter, then summed,
the resting level taken off and scaled to the DAC's levels. This is the
Time Pilot plugin's way (`src/tpsnd.c`):

```c
#define PCM_N 100u                      // samples a list
#define LIST_T 60036u                   // a list in the console's T
#define CONSOLE_HZ 3579545u
#define OVER 2u                         // bins a sample: 11,925 a second
#define LEVELS 1900.0f                  // DAC levels for MAME's 1.0 (Time Pilot's)

static uint64_t num, den, rem;          // the bins' ticks, a whole part and a remainder, so nothing drifts
static float fk[3], fy[3], hp_a, hp_x, hp_y;

void snd_init(void) {
    num = (uint64_t)ay.rate * LIST_T;
    den = (uint64_t)PCM_N * CONSOLE_HZ * OVER;
    float bins = (float)PCM_N * CONSOLE_HZ * OVER / LIST_T;
    for (int i = 0; i < 3; i++) fk[i] = ay8910_rc_k(1000.0 * 5100.0 / 6100.0, 220e-9, bins);   // 1 for no filter
    hp_a = expf(-2.0f * 3.14159265f * 15.0f / ((float)PCM_N * CONSOLE_HZ / LIST_T));         // a pole at 15 Hz
}

static int next_bin(void) {
    int n = (int)(num / den);
    rem += num % den;
    if (rem >= den) { rem -= den; n++; }
    return n;
}

void snd_pcm(int16_t *out, int count) {
    for (int k = 0; k < count; k++) {
        float x = 0;
        for (unsigned b = 0; b < OVER; b++) {
            int n = next_bin();
            float s[3] = {0, 0, 0};
            ay8910_run(&ay, n, s);
            for (int i = 0; i < 3; i++) {
                fy[i] += (s[i] / (float)n * 0.60f - fy[i]) * fk[i];   // the route's gain, then the RC filter
                x += fy[i];
            }
        }
        x /= OVER;
        hp_y = hp_a * (hp_y + x - hp_x);    // the resting level off
        hp_x = x;
        float v = hp_y * LEVELS * 64.0f;    // 64 to a DAC level
        if (v > 32767.0f) v = 32767.0f;
        if (v < -32767.0f) v = -32767.0f;
        out[k] = (int16_t)lrintf(v);
    }
}
```

The samples then go to the DAC: `lib/arcade`'s `arc_dac_samples()` takes
a list's `ARC_PCM_N` of them, or the plugin's own list code does. The filters run at the
bins' rate, not at the chip's as MAME's do, which is close at these
cut-offs. A board whose AY drives something else has to model that part
itself. Popeye's AY has `AY8910_RESISTOR_OUTPUT` with 2,000 ohm loads,
so each output is the chip's resistance in ohms, and MAME's netlist
turns the three into a voltage. That network is the board's. Jungle
King's port writes drive its DAC through `port_w`, which the lib calls
at once and never queues.

## What it costs on the cart

`proof/bench.c` built for the Cortex-M33 and run on `tools/armcount`
(150 MHz, all in SRAM, 571 lists from list 30 on), making the cart's
samples as above: 100 a list, 2 bins a sample, a one-pole filter on each
output. The writes are Time Pilot's music as MAME made it.

| Bench | Average | 99th percentile | Worst |
|---|---|---|---|
| Time Pilot's two AYs, three outputs each (`-DBENCH_TP`) | 1.37 ms (8%) | 1.45 ms | 1.45 ms |
| the plugin's own `tpay.c` on the same writes (`-DBENCH_TPAY`) | 1.22 ms (7%) | 1.30 ms | 1.31 ms |
| Jungle King's four: one with three outputs, three with one (`-DBENCH_JK`) | 3.08 ms (18%) | 3.49 ms | 3.62 ms |

That is about 0.5 ms a list for a chip with three outputs and 0.7 ms
for one with the single output, with the bench's own filters and mixing
on top. The general code costs about 12% more than Time Pilot's, which
knew its game uses no noise and no envelope. The hot code is in
`.time_critical.ay8910` (RAM): 4.7 KB at `-O2` (6.7 KB at `-O3`), plus
2.6 KB of setup in flash.

```sh
cd $KIT
cc -std=c11 -O2 -Ilib lib/ay8910/proof/replay.c lib/ay8910/ay8910.c -o $TMPDIR/replay -lm
$TMPDIR/replay $AY_WORK/timeplt/ay.log $AY_WORK/timeplt/hook -dump $TMPDIR/tp.bin \
    ay1:ay:01:1789772:0:S:f000:5000:f000:4000 ay2:ay:01:1789772:0:S:f000:7000:f000:6000
tools/armcount/build.sh $TMPDIR/bench.elf lib/ay8910/proof/bench.c -- -O3 -DBENCH_TP -DPICO_ON_DEVICE=1
python3 tools/armcount/armcount.py $TMPDIR/bench.elf --lists 600 --from 30 --load bench_data=$TMPDIR/tp.bin
# -DBENCH_TPAY: add $TP_SRC/tpay.c after bench.c, and -I$TP_SRC after --
```

## The test

From the kit's top folder (`lib/test.sh` runs it too):

```sh
cc -std=c11 -O1 -g -fsanitize=address,undefined -Wall -Wextra -Wno-missing-field-initializers -Ilib lib/ay8910/test.c -o aytest -lm && ./aytest
```

It checks:

- every output table against MAME's code for it, copied into the test:
  the AY's and the YM's levels, normalized and raw, the resistances, and
  every entry of the single output's table for both chips;
- the noise's register (its period of 131,071), the noise and envelope
  skips against ticks from 3,000 random states, and when the noise's
  bit can next change;
- all 16 envelope shapes on both chips against the datasheet's
  description, and runs against ticks;
- the bus: the read masks, the latch, the ports and their callbacks,
  unchanged writes not queued, the reset, a full queue, ticks past 2^32;
- 20 million ticks of random writes into five chips (an AY and a YM
  with three outputs, an AY and a YM with one, an AY with resistances),
  against a model that follows MAME's loop line by line. Every tick
  matches, and every run matches the sum of its ticks.

It prints `ay8910: all passed` and exits 0. It covers every line of
`ay8910.c`.

## How it was proven

Against MAME 0.288, sample by sample. `proof/compare.sh` plays a game in
MAME, headless, for 60 seconds (a coin, a start, then the button and
the stick now and then). `proof/aytap.lua` logs each write to the AYs'
addresses with the writing CPU's local time, each sound manager update,
and Jungle King's sound gate, and saves each AY's stream through MAME's
sound hook, before its gain. `proof/replay.c` makes the same writes into
the lib at MAME's ticks and compares every sample (`ay8910_tick`) and
every run of 31 ticks (`ay8910_run`) with MAME's.

```sh
export KIT=<the kit> TMPDIR=<a scratch folder>
AY_ROMS=<your junglek.zip> sh $KIT/lib/ay8910/proof/compare.sh junglek
AY_ROMS=<your popeye.zip> sh $KIT/lib/ay8910/proof/compare.sh popeye
AY_ROMS=<your timeplt.zip> sh $KIT/lib/ay8910/proof/compare.sh timeplt
```

The ROMs are copied to `$TMPDIR` for MAME's rompath and never go in the
repo. MAME runs with `SDL_VIDEODRIVER=dummy -video none -videodriver
dummy -window -nomaximize -sound none -nothrottle -skip_gameinfo
-seconds_to_run 60`.

| Game | Chips | Samples each | Unlike MAME's | Runs of 31, worst |
|---|---|---|---|---|
| Jungle King | ay1: three outputs, normalized | 11,250,001 | 0 | 1.9e-8 of the sum |
| | ay2: one output, raw (its ports the DAC) | 11,250,001 | 0 | 5.3e-8 |
| | ay3: one output | 11,250,001 | 0 | 1.1e-8 |
| | ay4: one output | 11,250,001 | 0 | 3.2e-8 |
| Popeye | resistances, 2,000 ohm loads | 15,000,001 | 0 | 1.9e-7 |
| Time Pilot | two, three outputs each | 13,423,261 | 0 | 1.8e-8 |

Every sample is the same float as MAME's. A run's sum differs from the
sum of MAME's samples only by float rounding, since the run multiplies
where MAME adds. Jungle King's 3.6 million data writes include its DAC's,
which go to `port_w`. Popeye's watchdog resets the AY, which the replay
doesn't model. The streams matched, so none came in those 60 seconds.
None of the three games has a YM2149: the test checks it against MAME's
code instead.

And against the Time Pilot plugin's own code (`$TP_SRC` is
`parrot-plugin-timeplt/src`), on Time Pilot's writes from the run above:

```sh
cc -std=c11 -O2 -Wall -Wextra -Ilib -I$TP_SRC lib/ay8910/proof/tpaycmp.c $TP_SRC/tpay.c lib/ay8910/ay8910.c -o $TMPDIR/tpaycmp -lm
$TMPDIR/tpaycmp $TMPDIR/ay8910-proof/timeplt/ay.log ticks   # 13,426,980 ticks of six outputs: 0 unlike tpay's
$TMPDIR/tpaycmp $TMPDIR/ay8910-proof/timeplt/ay.log means   # 706,683 bins of 19: worst 3.6e-8 of MAME's 1.0
```

So a board on the lib makes what the Time Pilot plugin makes, tick for
tick.

`replay.c` and `tpaycmp.c` use `unsigned __int128` for MAME's times, so
they build with GCC and Clang on a computer, not with MSVC or for the
cart. `ay8910.c` builds anywhere.
