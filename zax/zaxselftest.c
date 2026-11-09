/* Part of the Zaxnes fork of FCEUX (branch `zax`). See zax/README.md.
 * Copyright (C) 2026 the Zaxnes authors. Licensed GPL-2.0-or-later, as FCEUX is.
 *
 * A smoke test of the whole C API, and the build's link check: it references every entry point,
 * so the linker has to resolve everything the library needs to serve them. (The shared
 * `zaxfceux_linkcheck` target is the stricter proof -- see zax/CMakeLists.txt.)
 *
 * It is compiled as C on purpose, which is also a check that zaxfceux.h is usable from C.
 *
 *     zaxfceux_selftest                 -> create, version, destroy
 *     zaxfceux_selftest <rom> [frames]  -> load it, run it, print digests of what came out
 *
 * The digests are comparable with `zax-fceux`'s own test on the Rust side, which hashes the same
 * bytes the same way: FNV-1a over the frame's palette indices, the frame's emphasis bits and the
 * frame's samples as little-endian int16.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "zaxfceux.h"

/* FNV-1a's offset basis and prime. */
#define FNV_OFFSET 14695981039346656037ULL
#define FNV_PRIME  1099511628211ULL

static void on_log(void *user, const char *text)
{
	(void)user;
	printf("[core] %s\n", text);
}

static unsigned long long digest(const unsigned char *data, size_t len, unsigned long long h)
{
	size_t i;
	for (i = 0; i < len; i++)
	{
		h ^= data[i];
		h *= FNV_PRIME;
	}
	return h;
}

/* The basename of a path. FCEUX reports this name and uses it, with the image's MD5, against its
 * own cartridge database; passing the whole path would make the digests depend on where the file
 * happens to sit, and so comparable with nobody else's. */
static const char *basename_of(const char *path)
{
	const char *base = path;
	const char *scan;

	for (scan = path; *scan != 0; scan++)
	{
		if (*scan == '/' || *scan == 92)
		{
			base = scan + 1;
		}
	}

	return base;
}

#define CHECK(call)                                                      \
	do {                                                                 \
		const int32_t rc = (call);                                       \
		if (rc < 0) {                                                    \
			printf("FAIL %s -> %d\n", #call, (int)rc);                   \
			zax_destroy();                                               \
			return 1;                                                    \
		}                                                                \
	} while (0)

int main(int argc, char **argv)
{
	static unsigned char pixels[256 * 240];
	static unsigned char emphasis[256 * 240];
	static short samples[4096];
	unsigned long long pixel_hash = FNV_OFFSET;
	unsigned long long audio_hash = FNV_OFFSET;
	unsigned long long emphasis_hash = FNV_OFFSET;
	long long total_samples = 0;
	unsigned char *image = NULL;
	size_t image_len = 0;
	unsigned char *state = NULL;
	size_t state_len = 0;
	int frames = 60;
	int frame;
	int32_t got;
	int32_t hint;

	zax_set_log_sink(on_log, NULL);
	printf("%s\n", zax_version());

	CHECK(zax_create());
	printf("live=%d region=%d rate=%d\n",
		(int)zax_is_live(), (int)zax_get_region(), (int)zax_get_sample_rate());

	if (argc < 2)
	{
		zax_destroy();
		printf("no ROM given; create/destroy only. live=%d\n", (int)zax_is_live());
		return 0;
	}

	if (argc >= 3)
	{
		frames = atoi(argv[2]);
	}

	{
		FILE *f = fopen(argv[1], "rb");
		if (f == NULL)
		{
			printf("FAIL cannot open %s\n", argv[1]);
			zax_destroy();
			return 1;
		}
		fseek(f, 0, SEEK_END);
		image_len = (size_t)ftell(f);
		fseek(f, 0, SEEK_SET);
		image = (unsigned char *)malloc(image_len);
		if (image == NULL || fread(image, 1, image_len, f) != image_len)
		{
			printf("FAIL cannot read %s\n", argv[1]);
			fclose(f);
			free(image);
			zax_destroy();
			return 1;
		}
		fclose(f);
	}

	/* A second instance must be refused while the first is alive. */
	if (zax_create() != ZAX_ERR_ALREADY_LIVE)
	{
		printf("FAIL a second instance was allowed\n");
		zax_destroy();
		free(image);
		return 1;
	}

	CHECK(zax_set_sample_rate(48000));
	CHECK(zax_set_ram_init(ZAX_RAM_INIT_DEFAULT, 0));
	CHECK(zax_load_rom(image, image_len, basename_of(argv[1])));
	printf("loaded: has_rom=%d region=%d\n", (int)zax_has_rom(), (int)zax_get_region());
	CHECK(zax_reset());

	for (frame = 0; frame < frames; frame++)
	{
		CHECK(zax_set_input(0, 0));
		CHECK(zax_run_frame());
		CHECK(zax_get_frame_indices(pixels, sizeof(pixels)));
		CHECK(zax_get_frame_emphasis(emphasis, sizeof(emphasis)));
		pixel_hash = digest(pixels, sizeof(pixels), pixel_hash);
		emphasis_hash = digest(emphasis, sizeof(emphasis), emphasis_hash);

		got = zax_get_audio(samples, sizeof(samples) / sizeof(samples[0]));
		if (got < 0)
		{
			printf("FAIL zax_get_audio -> %d\n", (int)got);
			zax_destroy();
			free(image);
			return 1;
		}
		audio_hash = digest((const unsigned char *)samples, (size_t)got * sizeof(samples[0]),
			audio_hash);
		total_samples += got;
	}

	printf("frames=%lld pixels=%016llx emphasis=%016llx audio=%016llx samples=%lld\n",
		(long long)zax_frame_count(), pixel_hash, emphasis_hash, audio_hash, total_samples);

	/* Savestates: save, run on, load back, and check the picture returns to what it was. */
	hint = zax_state_size_hint();
	if (hint <= 0)
	{
		printf("FAIL zax_state_size_hint -> %d\n", (int)hint);
		zax_destroy();
		free(image);
		return 1;
	}
	state = (unsigned char *)malloc((size_t)hint);
	CHECK(zax_save_state(state, (size_t)hint, &state_len));
	printf("state: hint=%d written=%lu\n", (int)hint, (unsigned long)state_len);

	CHECK(zax_get_frame_indices(pixels, sizeof(pixels)));
	pixel_hash = digest(pixels, sizeof(pixels), FNV_OFFSET);

	/* A sentinel in work RAM, so the check below cannot pass by doing nothing: on a game whose
	 * picture is still -- and nestest's menu is -- comparing two frames would prove nothing. */
	CHECK(zax_write_memory(0x0010, 0x5A));

	for (frame = 0; frame < 10; frame++)
	{
		CHECK(zax_run_frame());
	}

	CHECK(zax_load_state(state, state_len));
	CHECK(zax_get_frame_indices(emphasis, sizeof(emphasis)));
	got = zax_read_memory(0x0010);
	printf("state round trip: picture %s, sentinel %s\n",
		digest(emphasis, sizeof(emphasis), FNV_OFFSET) == pixel_hash ? "came back" : "DIFFERENT",
		got != 0x5A ? "was rolled back" : "SURVIVED (the state did not load)");

	/* Memory. $0000 is work RAM, so a write there must read back. */
	CHECK(zax_write_memory(0x0010, 0xA5));
	got = zax_read_memory(0x0010);
	printf("memory: $0010 = %02X (%s)\n", (unsigned)got, got == 0xA5 ? "ok" : "DIFFERENT");

	/* A buffer too small must be refused, not truncated silently. */
	if (zax_get_frame_indices(pixels, 100) != ZAX_ERR_BUFFER_TOO_SMALL)
	{
		printf("FAIL a short frame buffer was accepted\n");
		zax_destroy();
		free(image);
		free(state);
		return 1;
	}

	CHECK(zax_power());
	zax_close_rom();
	printf("closed: has_rom=%d\n", (int)zax_has_rom());

	zax_destroy();
	printf("destroyed: live=%d\n", (int)zax_is_live());

	free(image);
	free(state);
	return 0;
}
