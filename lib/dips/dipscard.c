// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Parrot Cart contributors
//
// dipscard.c -- the switches on the card: <set>.dip beside the set (see
// dipscard.h). A file of its own, so a Mac model of a board can build
// dips.c without the card's code.
#include "dipscard.h"

#include <string.h>

// (built for size: it runs a few times a second at most, from the plugin's RAM)
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC optimize("Os")
#endif

// "<set>.dip" as UTF-16, as fs_create() wants it: its length
static int name16(const dips_t *d, uint16_t *name) {
    int n = 0;
    for (const char *s = d->g->set; *s && n < 8; s++) name[n++] = (uint8_t)*s;
    for (const char *s = ".dip"; *s; s++) name[n++] = (uint8_t)*s;
    return n;
}

// the file's first sector (it has only the one), without fs_open(): the
// plugin's own open file (its NVRAM's) stays open
static uint32_t first_lba(const fs_t *fs, const fs_file_t *f) {
    if (f->is_dir || f->first_clus < 2 || f->size < DIPS_FILE) return 0;
    return fs->heap_lba + ((f->first_clus - 2) << fs->spc_shift);
}

bool dips_load(dips_t *d, fs_t *fs, const char *folder, uint8_t sector[512]) {
    uint16_t name[16];
    fs_file_t f;
    bool made;
    d->loaded = false;
    if (fs_create(fs, folder, name, name16(d, name), 0, &f, &made) != FS_OK) return false;   // (size 0: never made)
    const uint32_t lba = first_lba(fs, &f);
    if (!lba || !fs->read(lba, sector)) return false;
    d->loaded = dips_decode(d, sector);
    return d->loaded;
}

bool dips_save(const dips_t *d, fs_t *fs, const char *folder, uint8_t sector[512]) {
    uint16_t name[16];
    fs_file_t f;
    bool made;
    if (!fs->write || fs_create(fs, folder, name, name16(d, name), DIPS_FILE, &f, &made) != FS_OK) return false;
    const uint32_t lba = first_lba(fs, &f);
    if (!lba) return false;
    memset(sector, 0, 512);
    dips_encode(d, sector);
    return fs->write(lba, sector);
}
