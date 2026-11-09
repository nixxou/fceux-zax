/* Part of the Zaxnes fork of FCEUX (branch `zax`). See zax/README.md.
 * Copyright (C) 2026 the Zaxnes authors. Licensed GPL-2.0-or-later, as FCEUX is.
 *
 * Exists for the linker, not for the user: a static archive with a missing FCEUD_* stub links
 * fine and only fails when Rust tries to use it, so the build keeps one executable that drags
 * the whole library in and must resolve every symbol it references.
 *
 * It is compiled as C on purpose, which is also a check that zaxfceux.h is usable from C.
 */

#include <stdio.h>

#include "zaxfceux.h"

static void on_log(void *user, const char *text)
{
	(void)user;
	printf("[core] %s\n", text);
}

int main(void)
{
	zax_set_log_sink(on_log, NULL);
	printf("%s\n", zax_version());
	return 0;
}
