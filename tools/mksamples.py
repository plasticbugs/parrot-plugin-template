#!/usr/bin/env python3
"""mksamples.py IN.wav [IN2.wav ...] -o OUT.bin|OUT.h [--rate 10749] [--voicing music|tv] [--name NAME]

Recordings ready for the cart's sample stream (docs/sampled-sound.md): one
byte a sample, an index into tools/mkpcmtable.py's table, 128 at rest. ffmpeg
does the work (any format it reads): one channel, a clean resample with the
sound above half the rate taken out first, the right loudness, and a limiter
that looks ahead, so no peak is cut off.

  --voicing music   the recording as it is, up to full loudness (the default)
  --voicing tv      for a TV's speaker: rumble out, a little treble, speech
                    and quiet parts brought up
  --rate N          samples a second: 10749 for the stream, 5950 for
                    examples/samples' lists

With several files, OUT.h has one array each, NAME_<file>. They get the same
gain, so their loudness against each other stays. Needs ffmpeg."""
import argparse, array, os, re, subprocess, sys

LIMIT = 0.7                             # peaks up to here are full scale
VOICING = {"music": "anull",
           "tv": "highpass=f=70,treble=g=4:f=2500,acompressor=threshold=0.14:ratio=3:attack=5:release=150:makeup=2"}


def ffmpeg(path, filters, rate):
    r = subprocess.run(["ffmpeg", "-v", "error", "-i", path, "-vn", "-ac", "1", "-af", filters, "-ar", str(rate),
                        "-f", "f32le", "-"], capture_output=True)
    if r.returncode:
        sys.exit(f"{path}: ffmpeg: {r.stderr.decode(errors='replace').strip()}")
    a = array.array("f"); a.frombytes(r.stdout)
    if not a:
        sys.exit(f"{path}: no sound in it")
    return a


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("files", nargs="+"); ap.add_argument("-o", "--out", required=True)
    ap.add_argument("--rate", type=int, default=10749); ap.add_argument("--voicing", choices=VOICING, default="music")
    ap.add_argument("--name", default="sample")
    a = ap.parse_args()
    if not a.out.endswith(".h") and len(a.files) > 1:
        sys.exit("several files go in a .h, or run it once for each .bin")
    # the peak first: the gain is the same for all of them
    peak = max(max(abs(v) for v in ffmpeg(f, "anull", 44100)) for f in a.files)
    if not peak:
        sys.exit("silence")
    out = []
    for f in a.files:
        s = ffmpeg(f, f"volume={1 / peak:.6f},{VOICING[a.voicing]},"
                      f"aresample={a.rate}:filter_size=64:phase_shift=10,"
                      f"alimiter=limit={LIMIT}:attack=2:release=50:level=false", a.rate)
        # 128 at rest, the middle of the table; plain rounding, no dither
        out.append(bytes(min(255, max(0, round(128 + 127.5 * v / LIMIT))) for v in s))
        n = out[-1]
        print(f"{f}: {len(n)} samples, {len(n) / a.rate:.2f} s, levels {min(n)} to {max(n)}, "
              f"{sum(v in (0, 255) for v in n)} at the ends")
    if a.out.endswith(".h"):
        with open(a.out, "w") as h:
            h.write(f"// made by tools/mksamples.py: a level a byte, {a.rate} a second, 128 at rest\n"
                    "#pragma once\n#include <stdint.h>\n")
            for f, n in zip(a.files, out):
                name = a.name if len(a.files) == 1 else a.name + "_" + re.sub(r"\W+", "_", os.path.splitext(os.path.basename(f))[0])
                h.write(f"#define {name.upper()}_LEN {len(n)}\nstatic const uint8_t {name}[{len(n)}] = {{\n")
                for i in range(0, len(n), 24):
                    h.write("  " + "".join(f"{v}," for v in n[i:i + 24]) + "\n")
                h.write("};\n")
    else:
        open(a.out, "wb").write(out[0])


if __name__ == "__main__":
    main()
