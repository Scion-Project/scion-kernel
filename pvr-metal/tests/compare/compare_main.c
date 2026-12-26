/* SPDX-License-Identifier: MIT-0 */
/*
 * pvr-compare [-o FOLDER] [-c CACHE] [-n LINES] CASE...: each case of reference.m's drawn or run by this project's driver on the software core, and
 * its pictures and buffers held against Apple's. Each in a process of its own. A line for each, and at the end the reasons.
 *
 *	same        nothing is further off than two GPUs may be (compare_look.c)
 *	nearly      less than one pixel in fifty is
 *	different   more are
 *	refused     the driver says so itself: why
 *	crashed     ... or the core stopped, in the way a chip would: why
 *
 * -o: pictures of all that is not the same, ours on the left, Apple's on the right. -c: where shaders are kept once they are made.
 */
#include "compare.h"

#include "../core/pvr_core.h"
#include "../pvr_stream_check.h"
#include "../sweep/sweep.h"

#include "mm_log.h"
#include "mm_objects.h"
#include "mmd_abi.h"
#include "pvr_device.h"
#include "pvr_fake.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define COMPARE_SECONDS         120u
#define COMPARE_NEARLY          50u     /* one part in so many may be wrong */

unsigned checks;                        /* of what reads command lists (pvr_stream_check.h) */

struct compare_job {
	const char *path, *to, *cache;
};

/* what is handed over in a sweep's result: how many are wrong of how many */
#define compare_wrong   words
#define compare_parts   scratch
#define compare_left    shareds /* what the shaders did that Metal leaves open: pvr_core.h */

static const char *
compare_name(const char *path)
{
	return strrchr(path, '/') != NULL ? strrchr(path, '/') + 1 : path;
}

static void
compare_piece_seen(const struct compare_job *job, const struct compare_piece *after, const uint8_t *is, struct sweep_result *result)
{
	const uint32_t kind = after->kind & ~(uint32_t)COMPARE_AFTER;
	const struct NmbTextureDescriptor *t = (const void *)(after + 1);
	struct compare_seen seen;

	if (kind == COMPARE_BUFFER) {
		compare_words(is, (const uint8_t *)(after + 1), after->bytes, &seen);
	} else {
		compare_texels(t, is, (const uint8_t *)(t + 1), &seen);
	}
	result->compare_parts += seen.parts;
	result->compare_wrong += seen.wrong;
	result->compare_left += kind != COMPARE_BUFFER ? seen.open : 0;
	if (seen.wrong != 0 && result->why[0] == 0) {
		snprintf(result->why, sizeof(result->why), "%s %u at %u is %s, not %s (%.3g)", kind == COMPARE_BUFFER ? "buffer" : kind == COMPARE_TEXTURE ? "texture" :
		    "target", after->index, seen.at, seen.is, seen.should, seen.worst);
	}
	if (seen.wrong != 0 && kind != COMPARE_BUFFER && job->to != NULL) {
		char path[1024];

		snprintf(path, sizeof(path), "%s/%s-%u.ppm", job->to, compare_name(job->path), after->index);
		compare_show(path, t, is, (const uint8_t *)(t + 1));
	}
}

static void
compare_one(void *with, struct sweep_result *result)
{
	const struct compare_job *job = with;
	struct NmbDevice *device = mmd_device_open("fake", job->cache);
	const struct compare_piece *p = NULL;
	struct compare_case is;
	struct compare_play play;
	struct pvr_core core;

	if (device == NULL || !compare_open(&is, job->path)) {
		fprintf(stderr, "pvr-compare: %s cannot be read\n", job->path);
		exit(1);
	}
	result->stage = compare_find(&is, COMPARE_GROUPS, 0, 0) != NULL ? 'k' : 'd';
	pvr_core_begin(&core, (struct pvr_fake *)mm_objects_gpu(device), &mm_objects_mm_device(device)->parts);
	core.may = true;
	if (!compare_play(&play, device, &is)) {
		result->end = SWEEP_REFUSED;
		snprintf(result->why, sizeof(result->why), "%s", mm_last_error());
		return;
	}
	result->temps = (uint32_t)(core.fragments + core.groups);
	while ((p = compare_next(&is, p)) != NULL) {
		if ((p->kind & COMPARE_AFTER) != 0) {
			compare_piece_seen(job, p, compare_play_read(&play, p), result);
		}
	}
	fflush(stdout);
	result->compare_left += core.open;
	result->end = SWEEP_MADE;
}

int
main(int argc, char **argv)
{
	unsigned same = 0, nearly = 0, different = 0, not_done = 0;
	const char *to = NULL, *cache = NULL;
	int first = 1;

	setenv("MM_VISIBLE", "1", 1);
	setenv("MM_WATCHDOG_S", "600", 1);      /* a core in software takes its time: COMPARE_SECONDS ends it */
	mm_switches_reread();
	for (; first + 1 < argc && argv[first][0] == '-'; first += 2) {
		if (argv[first][1] == 'n') {
			compare_lines = (unsigned)atoi(argv[first + 1]);
			continue;
		}
		*(argv[first][1] == 'c' ? &cache : &to) = argv[first + 1];
	}
	if (argc <= first) {
		fprintf(stderr, "usage: pvr-compare [-o FOLDER] [-c CACHE] [-n LINES] CASE...\n");
		return 2;
	}
	for (int i = first; i < argc; i++) {
		struct compare_job job = { argv[i], to, cache };
		struct sweep_result r;
		const char *end;

		if (getenv("PVR_COMPARE_HERE") != NULL) {
			r = (struct sweep_result){ 0 };
			compare_one(&job, &r);
		} else {
			sweep_alone(compare_one, &job, COMPARE_SECONDS, &r);
		}
		if (r.end != SWEEP_MADE) {
			end = sweep_end_name(r.end);
			not_done++;
			sweep_count(&r, compare_name(argv[i]));
		} else if (r.compare_wrong == 0) {
			end = "same";
			same++;
		} else if ((uint64_t)r.compare_wrong * COMPARE_NEARLY < r.compare_parts) {
			end = "nearly";
			nearly++;
		} else {
			end = "different";
			different++;
		}
		printf("%-9s %c %6u of %6u %6u ms %6u open %s%s%s\n", end, r.stage, r.end == SWEEP_MADE ? r.compare_wrong : 0, r.compare_parts, r.ms, r.compare_left,
		    compare_name(argv[i]), r.why[0] != 0 ? ": " : "", r.why);
	}
	printf("compared: same=%u nearly=%u different=%u not done=%u\n", same, nearly, different, not_done);
	if (not_done != 0) {
		sweep_reasons();
	}
	return different + not_done != 0;
}
