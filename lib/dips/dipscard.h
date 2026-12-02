// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Parrot Cart contributors
//
// dipscard.h -- a game's switches kept on the card: <set>.dip in the set's
// folder (where the menu found <set>.zip, as <set>.nv is), DIPS_FILE bytes
// in a file of its own. It's made the first time the page changes
// something, so a card whose user never opens the page gets no file.
//
// The file is read and written a sector at a time by its first cluster,
// without fs_open(), so the file the plugin keeps open for its NVRAM stays
// open. Writing it takes a few milliseconds (more the first time, when it's
// made): do it while the page is up, where a list the console runs twice
// is the page again.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "cvsd.h"
#include "dips.h"

// <set>.dip in folder (a path, "/ARCADE"): true if a good one was there,
// and then d->port (and d->edit) are its settings and d->loaded is true.
// sector: 512 bytes of scratch.
bool dips_load(dips_t *d, fs_t *fs, const char *folder, uint8_t sector[512]);
// d->port to <set>.dip in folder, made the first time: true if written
// (fs_set_writer() first)
bool dips_save(const dips_t *d, fs_t *fs, const char *folder, uint8_t sector[512]);
