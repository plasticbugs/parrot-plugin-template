# tools/mame-compare: a board model against MAME, frame by frame

A board model on the Mac (the plugin's board code, built for the Mac)
should match MAME's driver at every frame. This folder is the harness for
that, taken from the Mappy, Time Pilot and Robotron plugins' own tests and
made general. A small description file says what to dump. MAME dumps it
through a Lua script, the model dumps the same through a C header, and a
compare script says which frames and bytes differ.

| file | what it is |
|---|---|
| `mame-dump.sh` | runs MAME headless with `dump.lua` and writes `mame.dump`, `mame.pix`, `mame.taps` |
| `dump.lua` | MAME's side: the records, the pictures, the write log, the input script |
| `mame_compare.h` | the model's side, in C: the same records, pictures and write log, and the script reader |
| `compare.py` | two dumps (and pictures and write logs) side by side |
| `tapcheck.py` | a write log against the dump it came with |
| `pix2png.py` | the pictures as PNG files, turned as MAME shows them |
| `selftest.sh` | the self-test: no MAME, no ROMs |
| `examples/mappy.desc` | Mappy's description, the record its plugin's tests use |
| `examples/mappy-proof.sh` | the harness against the Mappy plugin's own compare |

## Using it

1. Write the description (below): the CPUs' registers and the memory
   ranges to dump each frame, the inputs the script can press, and the
   addresses whose writes to log (a sound chip's registers).
2. In the model's Mac host, write the same records with `mame_compare.h`.
   The header's top comment has the loop.
3. Run both and compare:

```sh
tools/mame-compare/mame-dump.sh game.desc out -roms ~/roms/game.zip -frames 3600 -script script.txt
./model_host ... -dump out/model.dump -pix out/model.pix -taps out/model.taps
tools/mame-compare/compare.py game.desc out/mame.dump out/model.dump out/mame.pix out/model.pix \
    --taps out/mame.taps out/model.taps
tools/mame-compare/pix2png.py out/mame.pix out/png --rot 90 --prefix mame
tools/png256.py diff out/mame.pix out/model.pix --out out/first.png
```

`compare.py` says whether the pictures match and where the first
difference is. `png256.py diff` gives each frame that differs, with how
many pixels and the box around them, and `--out` puts the first one
beside MAME's with the differences in magenta. `png256.py zoom
out/model.pix:600 sprite.png 96 120 16 16 8` blows up a part of frame
600.

`mame-dump.sh` copies the zip into a fresh rompath as `SYSTEM.zip` (more
`-roms` for a parent or a device's zip, under their own names). MAME runs
headless every time: `SDL_VIDEODRIVER=dummy`, `-video none -videodriver
dummy -window -nomaximize -sound none -nothrottle -skip_gameinfo`, and
`-seconds_to_run` (the frames at the description's fps, plus 30 seconds)
so it can't hang. Its config, NVRAM and snapshots go in the temporary
rompath, and `-noreadconfig` keeps any `mame.ini` out, so each run starts
the same. `-wav FILE` records MAME's sound as well, and `-debug` turns on
its debugger, headless, for a trace. The script exits 1 if MAME stopped
before the last frame, with the end of `mame.log`.

## The description

One line each, `#` to the end of a line is a comment, and a part's name
goes in quotes. Numbers can be hex (`0x4000`).

| line | what it says |
|---|---|
| `system mappy` | MAME's name for the system |
| `magic MPFR` | the 4 characters each record starts with (default `MCFR`) |
| `frames 3600`, `pixevery 60`, `fps 60` | the defaults for `mame-dump.sh` (600, 0, 60) |
| `screen :screen` | the screen to take pictures of |
| `range "name" CPU SPACE FIRST LAST` | bytes read through a CPU's space, as the CPU reads them |
| `share "name" TAG FIRST LAST` | bytes of a memory share |
| `regs "name" CPU REG:2 REG:1 ...` | registers by MAME's state names, each 1, 2 or 4 bytes, little-endian |
| `input NAME PORT MASK ...` | a name for the script: the port's fields with those masks |
| `tap NAME CPU SPACE FIRST LAST` | log every write to these addresses (NAME is one word) |
| `frames_by_time 0.01664` | number the frames by machine time (n at n times this) |

A record is the magic, the frame (u32), then the `range`, `share` and
`regs` parts in the file's order. `compare.py` reads the same file, so the
two sides can't disagree about the layout.

A range is read through the bus, handlers and all. Leave out an address
whose read changes something (a watchdog, an interrupt acknowledge, a
FIFO, a latch that clears) unless the model makes the same read, or MAME's
run and the model's part ways there.

## The input script and when inputs land

Script lines are `frame name hex`, 1 for pressed, held from that frame on.
The name is a description `input` (its fields, by mask) or a port's tag
such as `:IN0` (every field of the port, by its mask).

`dump.lua` runs in MAME's `frame_done`, at the VBLANK start, and sets
frame n's events there. Frame n has run by then, so the game first reads
them in frame n+1. The model must do the same: run frame n, then apply
frame n's events. Applying them before frame n makes a lasting
difference from that frame on. The self-test shows it (`-early`).

The frame number is how many frames dump.lua has seen. With `-debug`,
MAME calls frame_done once at time 0 as well. `dump.lua` doesn't count a
call before 1 ms, or a second call at the same time. For a run whose
script doesn't start at power on, `frames_by_time` numbers the frames by
the machine time instead, as the Robotron tests do.

## The files

- `.dump`: a record a frame, as above.
- `.pix`: for every Nth frame, the frame (u32), the width and height
  (u16), then B G R A a pixel. It is `screen:pixels()` in frame_done:
  the screen's own bitmap, before MAME turns it, finished at the VBLANK
  before (the screen keeps two and has just swapped them). The model
  writes the last picture it finished.
- `.taps`: a line a write: the tap's name, the frames done before it, the
  address, the data and the machine time inside the write (whole seconds,
  attoseconds). MAME's CPUs count each bus cycle as they make it, so this
  is the end of the write's own cycle. For lib/m6809, that is the
  instruction's start plus `m6809_write_cycles` (`lib/m6809/README.md`,
  "Write timing"). The lines are in the order MAME ran the writes, and
  each CPU runs its timeslice ahead of the others, so times on different
  CPUs can go back. A model on lib/sched runs them in the same order.

## What fails

`compare.py` prints each part's matching frames and its first difference.
MAME can stop a CPU partway through an instruction at a frame's end, so
one or two bytes that differ for a single frame are counted but pass. A
range or a share fails when more than two of its bytes differ in a frame,
or a byte still differs the frame after. Registers are shown, with the
register's name, but don't fail, because MAME's PC can be inside an
instruction. Any picture difference fails. Write logs fail when the writes
or their order differ, or when a write's time is off by more than
`--slack-us` (default 0). `--strict` fails any difference at all, as the
Time Pilot tests do, `--from N` starts at frame N and `--show N` lists N
differing frames a part.

`tapcheck.py DESC DUMP TAPS PART [NAME=OFFSET]` checks a log against the
dump it came with: each frame's bytes in PART with the next frame's
logged writes applied must be the next frame's bytes. That shows no write
was missed or misread. `snd_sub=0x4000` moves a tap's addresses into the
part's (the sub CPU's $0000 is the main CPU's $4000 on Mappy).

## Things the scripts take care of

- MAME runs an autoboot script again on a soft reset, and the old taps
  and frame_done callback are still there. `dump.lua` sets up once, under
  a global.
- MAME runs on a little after `exit()`. Nothing is written after the last
  frame.
- A write tap's callback must return nothing: MAME writes what it
  returns.
- `read_range` is used when the space has it and `read_u8` when not. The
  bytes are the same (the Mappy proof below compares them).

Traces of every instruction are a separate tool: MAME's debugger, headless
(`-debug -debugger none`), as the porting guide's "Trace" says. For the
sound itself, `-wav` records MAME's and `tools/wavlevel.py` compares the
loudness. A tap on the sound chip's registers compares what drives it.

## The self-test

```sh
tools/mame-compare/selftest.sh
```

It needs a C compiler and Python 3, and no MAME or ROMs. It builds the
kit's own Lua (`lua/vendor`) with a little of `io` and `os`, and runs
`dump.lua` in a fake MAME (`selftest/fake_mame.lua`) around a made-up
board. `selftest/model.c` writes the same board through `mame_compare.h`.
It checks that:

- the two write the same dump, pictures and write log, byte for byte,
  with a frame_done at time 0 first, the script run twice and a frame
  after exit, and with `frames_by_time` too
- `compare.py` passes the same run and a one-frame glitch, shows a
  register difference, and fails a lasting difference, three bytes in a
  frame, a picture, a write's data and a write's time (and passes that
  within `--slack-us`), and inputs applied a frame early
- `tapcheck.py` passes the log and catches a wrong write
- `pix2png.py` turns the pictures
- `mame-dump.sh`, with a stand-in `mame`, passes every headless flag and
  `-seconds_to_run`, never `-fullscreen`, puts the zips in the rompath,
  and fails when MAME stops early

## How it was proven

`examples/mappy-proof.sh` runs the Mappy plugin's own `test/mp/compare.sh`
(its mp_host, built in `$TMPDIR`, against MAME with its own `mpdump.lua`),
then MAME again through `mame-dump.sh` with `examples/mappy.desc` and the
same input script, then `compare.py` on the new MAME dump and mp_host's.
On MAME 0.288 with mappy.zip:

```sh
MP_ROMS=~/roms/mappy.zip tools/mame-compare/examples/mappy-proof.sh ../parrot-plugin-mappy attract
MP_ROMS=~/roms/mappy.zip tools/mame-compare/examples/mappy-proof.sh ../parrot-plugin-mappy game
```

| | attract (3600 frames) | game (7800 frames, mp_host's bot) |
|---|---|---|
| MAME's dumps, Mappy's and this folder's | the same bytes (40,795,200) | the same bytes (88,389,600) |
| MAME's pictures | the same bytes (60) | the same bytes (130) |
| the compare's lines and exit status | the same, 0 | the same, 0 |
| tapcheck.py on the 15XX's registers | 90,368 writes, 3599 frames, none wrong | 224,768 writes, 7799 frames, none wrong |

The compare itself, attract mode:

```
frames compared: 3600 (1..3600)
  video RAM            3587/3600 frames identical, first difference frame 14 at 00B7 (00 vs C4)
  work RAM             3583/3600 frames identical, first difference frame 6 at 10D3 (E8 vs 30)
  15XX                 3597/3600 frames identical, first difference frame 697 at 4262 (5C vs D0)
  58XXs                3600/3600 frames identical
  main CPU registers   1279/3600 frames identical, first lasting difference frame 6 at byte 6 (D3 vs D4) [X]
  sub CPU registers    1065/3600 frames identical, first lasting difference frame 1 at byte 1 (00 vs E0) [PC]
  picture              60/60 identical
```

The RAM differences are single frames where MAME stopped a 6809 inside an
instruction. A run with `-debug` gives the same first 120 frames, byte
for byte.
