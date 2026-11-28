// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Parrot Cart contributors
//
// arcroms.h -- a board's ROMs from the user's card: each file known by
// its size and CRC-32, never by its name, loose or in a zip (MAME's set,
// as it is). Part of lib/arcade (README.md there).
//
// The plugin lists its ROMs (MAME's names, sizes and CRC-32s, from the
// driver's ROM_START) with where each one's bytes go, and
// arc_roms_load reads every file in its folder on the card (HOME), then
// a zip of its own name in the card's top folder, until all are found. A
// zip is never read whole: its directory, then each wanted entry's packed
// bytes into buf and unpacked after them. A file found once isn't taken
// again, and a file of the right size with the wrong CRC-32 is passed
// over, so a clone's ROMs are never mixed in.
//
//   static const arc_rom_t roms[] = {
//       {"tm1", 0x2000, 0x1551f1b9, maincpu},
//       {"tm2", 0x2000, 0x58636cb5, maincpu + 0x2000}, ...
//   };
//   uint32_t found = arc_roms_load(fs, "/TIMEPLT", "/TIMEPLT.ZIP", roms, n, buf, max, tick);
//   if (found != ARC_ROMS_ALL(n)) { ... arc_roms_missing(roms, n, found, &first) ... }
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "cvsd.h"                       // fs_t (the SDK's sdplayer/fsro.h)

typedef struct {
    const char *name;                   // MAME's name, for messages
    uint32_t size, crc;                 // its size and CRC-32
    uint8_t *to;                        // where its bytes go (size of room)
} arc_rom_t;

#define ARC_ROMS_MAX 32
#define ARC_ROMS_ALL(n) ((n) >= 32 ? 0xFFFFFFFFu : (1u << (n)) - 1)

uint32_t arc_crc32(uint32_t crc, const void *p, uint32_t n);

// Every file in home (a folder: loose ROMs, and zips of them), then the
// zip `zip` (a path: "/NAME.ZIP"; NULL: none), until all n (up to 32) are
// found. buf: max bytes of room (a zip's directory, and a packed ROM with
// the ROM after it, must fit: the biggest ROM, twice, and 4 KB is
// plenty). tick: called between sectors (to serve the console), or NULL.
// Returns the found bits: bit i for roms[i].
uint32_t arc_roms_load(fs_t *fs, const char *home, const char *zip, const arc_rom_t *roms, int n, uint8_t *buf,
                       uint32_t max, void (*tick)(void));
// The missing ones: how many, and the first one's name in *first
int arc_roms_missing(const arc_rom_t *roms, int n, uint32_t found, const char **first);

// ---- the same from any file ------------------------------------------------------------
// what arc_roms_load does with each file, for a file read some other way:
// read(ctx, pos, dst, n) reads n bytes of it from pos. Returns found, with
// the ROMs it held added.
typedef bool (*arc_read_fn)(void *ctx, uint32_t pos, uint8_t *dst, uint32_t n);
uint32_t arc_roms_take(arc_read_fn read, void *ctx, uint32_t size, const arc_rom_t *roms, int n, uint32_t found,
                       uint8_t *buf, uint32_t max);
