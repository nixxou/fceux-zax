// Part of the Zaxnes fork of FCEUX (branch `zax`). See zax/README.md.
// Copyright (C) 2026 the Zaxnes authors. Licensed GPL-2.0-or-later, as FCEUX is.
//
// `src/version.h` includes "scmrev.h" unconditionally under MSVC (see its line 27); upstream
// generates that file from the working copy's revision with `scripts/genGitHdr.bat`. The core-only
// build has no such step and must not have one -- the library has to be reproducible -- so this
// file stands in for it and reports no revision, which is exactly what the non-MSVC branch of
// `version.h` does when SVN_REV is undefined.
//
// It is found because `#include "scmrev.h"` falls through to the include path: `src/scmrev.h` does
// not exist in the repository, and `zax/` is on that path. No FCEUX file is patched for this.

#ifndef ZAX_SCMREV_H
#define ZAX_SCMREV_H

#define SCM_REV_STR ""

#endif // ZAX_SCMREV_H
