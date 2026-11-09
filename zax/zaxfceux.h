// Part of the Zaxnes fork of FCEUX (branch `zax`). See zax/README.md.
// Copyright (C) 2026 the Zaxnes authors. Licensed GPL-2.0-or-later, as FCEUX is.
//
// The C ABI Zaxnes calls into FCEUX through, and the only surface it may use: no C++ type and no
// exception crosses it, every buffer comes with its length, and the header stands on its own
// (it includes nothing of FCEUX's).
//
// Step 2 of lot FCEUX-1 declares only the version string; step 3 adds the rest.

#ifndef ZAXFCEUX_H
#define ZAXFCEUX_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// A line of diagnostics from the core, including the reason a ROM was refused. `text` is
// NUL-terminated and owned by the library; copy it if you keep it.
typedef void (*zax_log_fn)(void *user, const char *text);

// Installs (or, with a null sink, removes) the receiver of the core's diagnostics. Safe to call
// before any core exists; not safe to call while a frame is running.
void zax_set_log_sink(zax_log_fn sink, void *user);

// The library's version: the FCEUX version it forks, the fork's own revision and the build's
// configuration. NUL-terminated, static storage, never null.
const char *zax_version(void);

#ifdef __cplusplus
} // extern "C"
#endif

#endif // ZAXFCEUX_H
