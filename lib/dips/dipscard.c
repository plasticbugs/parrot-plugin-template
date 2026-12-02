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

#define SET_MAX 12                      // a set's name, as far as the file's name takes it

// "<folder>/<set>.dip", for fs_find()
static bool path_of(const dips_t *d, const char *folder, char *p) {
    size_t n = strlen(folder);
    if (n + 1 + SET_MAX + 5 > FS_LNAME) return false;
    memcpy(p, folder, n);
    if (!n || p[n - 1] != '/') p[n++] = '/';
    for (int k = 0; k < SET_MAX && d->g->set[k]; k++) p[n++] = d->g->set[k];
    memcpy(p + n, ".dip", 5);
    return true;
}

// the file's first sector (it has only the one), without fs_open(): the
// plugin's own open file (its NVRAM's) stays open
static uint32_t first_lba(const fs_t *fs, const fs_file_t *f) {
    if (f->is_dir || f->first_clus < 2 || f->size < DIPS_FILE) return 0;
    return fs->heap_lba + ((f->first_clus - 2) << fs->spc_shift);
}

// <set>.dip if it's there: its first sector's LBA, or 0
static uint32_t find(const dips_t *d, fs_t *fs, const char *folder) {
    char path[FS_LNAME];
    fs_file_t f;
    if (!path_of(d, folder, path) || fs_find(fs, path, &f) != FS_OK) return 0;
    return first_lba(fs, &f);
}

bool dips_load(dips_t *d, fs_t *fs, const char *folder, uint8_t sector[512]) {
    d->loaded = false;
    const uint32_t lba = find(d, fs, folder);
    if (!lba || !fs->read(lba, sector)) return false;
    d->loaded = dips_decode(d, sector);
    return d->loaded;
}

bool dips_save(const dips_t *d, fs_t *fs, const char *folder, uint8_t sector[512]) {
    if (!fs->write) return false;
#ifdef DIPS_NO_CREATE
    const uint32_t lba = find(d, fs, folder);
#else
    // "<set>.dip" as UTF-16, as fs_create() wants it: made if it isn't there
    uint16_t name[SET_MAX + 4];
    int n = 0;
    for (const char *s = d->g->set; *s && n < SET_MAX; s++) name[n++] = (uint8_t)*s;
    for (const char *s = ".dip"; *s; s++) name[n++] = (uint8_t)*s;
    fs_file_t f;
    bool made;
    if (fs_create(fs, folder, name, n, DIPS_FILE, &f, &made) != FS_OK) return false;
    const uint32_t lba = first_lba(fs, &f);
#endif
    if (!lba) return false;
    memset(sector, 0, 512);
    dips_encode(d, sector);
    return fs->write(lba, sector);
}
