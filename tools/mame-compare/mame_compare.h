// tools/mame-compare/mame_compare.h -- the Mac model's side of a compare:
// the same records, pictures and write log that dump.lua writes in MAME, and
// the input script it reads (README.md). Header only, plain C11, for a
// test host on the Mac (stdio). Not for the cart.
//
//   FILE *dump = fopen("model.dump", "wb");
//   for (uint32_t n = 1; n <= frames; n++) {
//       board_frame();                            // to the VBLANK start, where MAME's frame_done runs
//       if (pix && n % pixevery == 0) mc_pix(pix, n, W, H, shown_rgb);
//       for (int i = 0; i < s.n; i++)             // this frame's events: the game sees them from n + 1
//           if (s.ev[i].frame == n) board_input(s.ev[i].name, s.ev[i].value);
//       mc_begin(dump, "MPFR", n);                // then the parts in the description's order
//       mc_bytes(dump, ram, 0x2800);
//       mc_u16(dump, pc); mc_u8(dump, cc);        // registers little-endian, as dump.lua packs them
//   }
//
// The picture MAME's screen:pixels() gives in frame_done is the one
// finished at the VBLANK before (the screen keeps two bitmaps and has just
// swapped them), so keep the last one drawn and write that.
#pragma once
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ---- the dump: a record a frame
static inline void mc_u8(FILE *f, unsigned v) { fputc((int)(v & 0xFF), f); }
static inline void mc_u16(FILE *f, unsigned v) { mc_u8(f, v); mc_u8(f, v >> 8); }
static inline void mc_u32(FILE *f, uint32_t v) { mc_u16(f, v & 0xFFFF); mc_u16(f, v >> 16); }
static inline void mc_bytes(FILE *f, const void *p, size_t n) { fwrite(p, 1, n, f); }
// the record's start: the description's magic (4 characters) and the frame
static inline void mc_begin(FILE *f, const char *magic, uint32_t frame) {
    fwrite(magic, 1, 4, f);
    mc_u32(f, frame);
}

// ---- the pictures: the frame, width and height, then B G R A a pixel.
// rgb is 0xRRGGBB a pixel, row by row (MAME's rgb_t without its alpha).
static inline void mc_pix(FILE *f, uint32_t frame, int w, int h, const uint32_t *rgb) {
    mc_u32(f, frame);
    mc_u16(f, (unsigned)w);
    mc_u16(f, (unsigned)h);
    for (long i = 0; i < (long)w * h; i++) {
        const uint32_t c = rgb[i];
        const uint8_t px[4] = {(uint8_t)c, (uint8_t)(c >> 8), (uint8_t)(c >> 16), 0xFF};
        fwrite(px, 1, 4, f);
    }
}

// ---- the write log: a tap's name (one word, as in the description), the
// frames done before the write, its address and data, and the machine time
// inside the write as MAME's attotime: whole seconds and attoseconds. MAME's
// CPU has counted the write's own bus cycle by then (for lib/m6809, add
// m6809_write_cycles to the instruction's start: its README, "Write timing").
static inline void mc_tap(FILE *f, const char *name, uint32_t frames_done, unsigned addr, unsigned data,
                          uint32_t seconds, int64_t attoseconds) {
    fprintf(f, "%s %u %04X %02X %u %lld\n", name, (unsigned)frames_done, addr & 0xFFFF, data & 0xFF, (unsigned)seconds,
            (long long)attoseconds);
}
// the same with the attoseconds allowed to run past a second (a time kept as
// seconds and an offset, such as lib/sched's from its epoch): put right first
#define MC_ATTOS_PER_SEC 1000000000000000000LL
static inline void mc_tap_at(FILE *f, const char *name, uint32_t frames_done, unsigned addr, unsigned data, int64_t seconds,
                             int64_t attoseconds) {
    seconds += attoseconds / MC_ATTOS_PER_SEC;
    attoseconds %= MC_ATTOS_PER_SEC;
    mc_tap(f, name, frames_done, addr, data, (uint32_t)seconds, attoseconds);
}

// ---- the input script: "frame name hex" lines, held from that frame on.
// name is the description's input (its fields by mask) or a port's tag
// (every field of the port by its mask, a tag starting with ':'). An event
// on frame n is set in MAME at frame n's frame_done, so the game reads it
// from frame n + 1 on: apply it after running frame n.
typedef struct {
    uint32_t frame;
    char name[24];
    unsigned value;
} mc_event_t;
typedef struct {
    mc_event_t *ev;
    int n;
} mc_script_t;

// all of the file's events, in its order (0 and an empty script for no file)
static inline int mc_script_load(const char *path, mc_script_t *s) {
    s->ev = NULL;
    s->n = 0;
    if (!path) return 0;
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    int cap = 0;
    char line[256];
    while (fgets(line, sizeof line, f)) {
        mc_event_t e;
        unsigned frame, value;          // (not uint32_t: that's long on some compilers)
        if (sscanf(line, " %u %23s %x", &frame, e.name, &value) != 3) continue;
        e.frame = frame;
        e.value = value;
        if (s->n == cap) {
            cap = cap ? cap * 2 : 256;
            mc_event_t *p = (mc_event_t *)realloc(s->ev, (size_t)cap * sizeof *p);
            if (!p) { fclose(f); return -1; }
            s->ev = p;
        }
        s->ev[s->n++] = e;
    }
    fclose(f);
    return 0;
}
static inline void mc_script_free(mc_script_t *s) { free(s->ev); s->ev = NULL; s->n = 0; }

// a port's value after an event, 1 for pressed, as MAME's fields see it:
// the bits in masks (the description's input) set from v, the rest as they
// were. masks 0 for an event by the port's tag, which sets every field.
// An active-low port inverts this when the board reads it.
static inline unsigned mc_apply(unsigned held, unsigned masks, unsigned v) {
    if (!masks) return v;
    return (held & ~masks) | (v & masks);
}
