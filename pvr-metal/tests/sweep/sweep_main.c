/* SPDX-License-Identifier: MIT-0 */
/*
 * pvr-sweep LIBRARY...: each function of each .metallib made into a program of the core, on its own; or of a module of AIR
 * (LLVM's bitcode, one function).
 * PVR_SWEEP_ONE=NAME: only that one, in this process, where a debugger sees it. PVR_SWEEP_SECONDS=N: how long one may take (60).
 */
#include "sweep.h"

#include "mm_log.h"
#include "mm_objects.h"
#include "mmd_abi.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void *
sweep_file(const char *path, size_t *size)
{
	FILE *f = fopen(path, "rb");
	long n = 0;
	char *bytes = NULL;

	if (f != NULL && fseek(f, 0, SEEK_END) == 0 && (n = ftell(f)) > 0 && fseek(f, 0, SEEK_SET) == 0 && (bytes = malloc((size_t)n)) != NULL &&
	    fread(bytes, 1, (size_t)n, f) != (size_t)n) {
		free(bytes);
		bytes = NULL;
	}
	if (f != NULL) {
		fclose(f);
	}
	*size = (size_t)n;
	return bytes;
}

/* LLVM's bitcode as it is, or in the wrapper it has for Apple's systems */
static bool
sweep_is_module(const void *bytes, size_t size)
{
	return size > 4 && (memcmp(bytes, "BC\xc0\xde", 4) == 0 || memcmp(bytes, "\xde\xc0\x17\x0b", 4) == 0);
}

static void
sweep_library(struct mm_device *device, const char *path, unsigned seconds, const char *only)
{
	size_t size;
	void *bytes = sweep_file(path, &size);
	bool module = bytes != NULL && sweep_is_module(bytes, size);
	struct mm_air_library *library = bytes != NULL ? mm_air_library_new(bytes, size, module) : NULL;

	if (library == NULL) {
		printf("library %s: %s\n", path, bytes != NULL ? mm_last_error() : "cannot be read");
		free(bytes);
		return;
	}
	printf("library %s: %u functions\n", path, mm_air_library_count(library));
	for (unsigned i = 0; i < mm_air_library_count(library); i++) {
		struct sweep_function one = { device, library, i };
		struct sweep_result r = { .stage = '-' };
		const char *name = mm_air_library_name(library, i);

		if (only != NULL && strcmp(only, name) != 0) {
			continue;
		}
		if (only != NULL) {
			sweep_function(&one, &r);
		} else {
			sweep_alone(sweep_function, &one, seconds, &r);
		}
		sweep_count(&r, name);
		printf("%-7s %c %6u ms %6u words %3u temps %3u shareds %6u scratch %s%s%s\n", sweep_end_name(r.end), r.stage, r.ms, r.words, r.temps,
		    r.shareds, r.scratch, name, r.why[0] != 0 ? ": " : "", r.why);
	}
	mm_air_library_destroy(library);
	free(bytes);
}

int
main(int argc, char **argv)
{
	const char *seconds = getenv("PVR_SWEEP_SECONDS");
	struct NmbDevice *device;

	setenv("MM_VISIBLE", "1", 1);
	mm_switches_reread();
	if (argc < 2 || (device = mmd_device_open("fake", NULL)) == NULL) {
		fprintf(stderr, "usage: pvr-sweep LIBRARY...\n");
		return 2;
	}
	for (int i = 1; i < argc; i++) {
		sweep_library(mm_objects_mm_device(device), argv[i], seconds != NULL ? (unsigned)atoi(seconds) : 60u, getenv("PVR_SWEEP_ONE"));
	}
	sweep_reasons();
	return 0;
}
