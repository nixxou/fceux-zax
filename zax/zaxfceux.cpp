// Part of the Zaxnes fork of FCEUX (branch `zax`). See zax/README.md.
// Copyright (C) 2026 the Zaxnes authors. Licensed GPL-2.0-or-later, as FCEUX is.
//
// The implementation of the C API of `zaxfceux.h`. Step 2 of lot FCEUX-1 has only the version
// string here; step 3 adds the instance, ROM loading, the frame, audio, savestates and memory.

#include <cstdio>

#include "types.h"
#include "version.h"

#include "zaxfceux.h"

const char *zax_version(void)
{
	static char version[128] = {};
	if (version[0] == '\0')
	{
		snprintf(version, sizeof(version), "zaxfceux (FCEUX %d.%d.%d core, %s)",
			FCEU_VERSION_MAJOR, FCEU_VERSION_MINOR, FCEU_VERSION_PATCH,
#if defined(NDEBUG)
			"release"
#else
			"debug"
#endif
		);
	}

	return version;
}
