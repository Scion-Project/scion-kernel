/* SPDX-License-Identifier: MIT-0 */
/*
 * sbmg.c, part of b.dylib (backboardd; tools/ios27/s9/build-small-libs.sh): MobileGestalt's questions from backboardd,
 * timed, and the glass colour ones answered here. What and why: sbmg.h. Off unless bb_mg is on the boot line.
 *
 * The calls are dyld interposes, so they catch every library in backboardd that calls MobileGestalt from outside it
 * (CoreBrightness's calls are), not the library's calls to itself. Reports go to /dev/console, at most 60 lines.
 */
#include <CoreFoundation/CoreFoundation.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "../../../userland/src/scion_bootline.h"
#include "sbmg.h"

extern CFTypeRef MGCopyAnswer(CFStringRef key, CFDictionaryRef options);
extern int32_t MGGetSInt32Answer(CFStringRef key, int32_t default_value);
extern bool MGGetBoolAnswer(CFStringRef key);

static unsigned gMode;
static int gLines;

static void
sbmg_say(const char *format, ...)
{
	char line[256];
	va_list ap;
	int n, fd;

	if (__atomic_fetch_add(&gLines, 1, __ATOMIC_RELAXED) >= 60) {
		return;
	}
	va_start(ap, format);
	n = vsnprintf(line, sizeof(line) - 1, format, ap);
	va_end(ap);
	if (n < 0) {
		return;
	}
	if (n > (int)sizeof(line) - 2) {
		n = (int)sizeof(line) - 2;
	}
	line[n++] = '\n';
	fd = open("/dev/console", O_WRONLY | O_NOCTTY | O_NONBLOCK);
	if (fd >= 0) {
		(void)write(fd, line, (size_t)n);
		close(fd);
	}
}

static void
sbmg_name(CFStringRef key, char *name, size_t size)
{
	if (key == NULL || CFGetTypeID(key) != CFStringGetTypeID() ||
	    !CFStringGetCString(key, name, (CFIndex)size, kCFStringEncodingUTF8)) {
		snprintf(name, size, "?");
	}
}

static void
sbmg_timed(const char *key, uint64_t start)
{
	uint64_t ms = (clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - start) / 1000000;

	if (sbmg_report(gMode, ms)) {
		sbmg_say("bb_mg: %s took %llu ms%s", key, (unsigned long long)ms, pthread_main_np() ? " (main thread)" : "");
	}
}

static CFTypeRef
sbmg_MGCopyAnswer(CFStringRef key, CFDictionaryRef options)
{
	char name[64];
	uint64_t start;
	CFTypeRef answer;

	if (gMode == 0) {
		return MGCopyAnswer(key, options);
	}
	sbmg_name(key, name, sizeof(name));
	if (sbmg_answer_now(gMode, name)) {
		sbmg_say("bb_mg: %s answered at once (none)", name);
		return NULL;
	}
	start = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
	answer = MGCopyAnswer(key, options);
	sbmg_timed(name, start);
	return answer;
}

static int32_t
sbmg_MGGetSInt32Answer(CFStringRef key, int32_t default_value)
{
	char name[64];
	uint64_t start;
	int32_t answer;

	if (gMode == 0) {
		return MGGetSInt32Answer(key, default_value);
	}
	sbmg_name(key, name, sizeof(name));
	if (sbmg_answer_now(gMode, name)) {
		sbmg_say("bb_mg: %s answered at once (the default, %d)", name, default_value);
		return default_value;
	}
	start = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
	answer = MGGetSInt32Answer(key, default_value);
	sbmg_timed(name, start);
	return answer;
}

static bool
sbmg_MGGetBoolAnswer(CFStringRef key)
{
	char name[64];
	uint64_t start;
	bool answer;

	if (gMode == 0) {
		return MGGetBoolAnswer(key);
	}
	sbmg_name(key, name, sizeof(name));
	start = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
	answer = MGGetBoolAnswer(key);
	sbmg_timed(name, start);
	return answer;
}

__attribute__((used)) static const struct {
	const void *replacement;
	const void *replacee;
} sbmg_interposes[] __attribute__((section("__DATA,__interpose"))) = {
	{ (const void *)sbmg_MGCopyAnswer, (const void *)MGCopyAnswer },
	{ (const void *)sbmg_MGGetSInt32Answer, (const void *)MGGetSInt32Answer },
	{ (const void *)sbmg_MGGetBoolAnswer, (const void *)MGGetBoolAnswer },
};

__attribute__((constructor)) static void
sbmg_init(void)
{
	if (strcmp(getprogname(), "backboardd") != 0) {
		return;
	}
	gMode = (unsigned)scion_boot_arg_number("bb_mg", 0);
	if (gMode != 0) {
		sbmg_say("bb_mg: %#x in backboardd pid %d (1: report slow MobileGestalt questions, 2: glass colour answered here)",
		    gMode, getpid());
	}
}
