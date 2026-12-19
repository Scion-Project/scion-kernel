/* SPDX-License-Identifier: MIT-0 */
/*
 * sbca_warmup_test.c: host test of userland/src/sbca_warmup.h under ASan/UBSan.
 * Usage: sbca_warmup_test <case>
 *   cases: default, zero, prefix, suffix, badslot, warm1, warm2
 */
#include <assert.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* the header's clock, faked: renamed so it never meets the one macOS's <time.h> declares (time.h is in first, so the
 * header's own include of it is a no-op and keeps the SDK's declaration under its real name) */
#ifndef CLOCK_UPTIME_RAW
#define CLOCK_UPTIME_RAW 8
#endif
#define clock_gettime_nsec_np sbca_test_clock_gettime_nsec_np
static uint64_t fake_clock_ns = 1000000000ULL;

static uint64_t
clock_gettime_nsec_np(int clk_id)
{
	assert(clk_id == CLOCK_UPTIME_RAW);
	fake_clock_ns += 250000000ULL;
	return fake_clock_ns;
}

static char log_buf[4096];
static size_t log_len;

static void
say(const char *fmt, ...)
{
	va_list ap;
	int n;

	va_start(ap, fmt);
	n = vsnprintf(log_buf + log_len, sizeof(log_buf) - log_len, fmt, ap);
	va_end(ap);
	assert(n > 0 && log_len + (size_t)n < sizeof(log_buf));
	log_len += (size_t)n;
}

static const char *test_bootline = "";

#define SCION_BOOTLINE_SYSCTLBYNAME mock_sysctlbyname
static int
mock_sysctlbyname(const char *name, void *oldp, size_t *oldlenp, const void *newp, size_t newlen)
{
	size_t need;

	(void)newp;
	(void)newlen;
	if (strcmp(name, "kern.bootargs") != 0) {
		return -1;
	}
	need = strlen(test_bootline) + 1;
	if (!oldp) {
		*oldlenp = need;
		return 0;
	}
	if (*oldlenp < need) {
		*oldlenp = 0;
		return -1;
	}
	memcpy(oldp, test_bootline, need);
	*oldlenp = need;
	return 0;
}

#include "../../../userland/src/scion_bootline.h"

static void orig_warmup(void *context, bool flag);
static void (*mock_slot)(void *, bool) = orig_warmup;
static int orig_calls;
static void *last_ctx;
static bool last_flag;
static int replace_calls;
static bool allow_replace = true;

static void
orig_warmup(void *context, bool flag)
{
	orig_calls++;
	last_ctx = context;
	last_flag = flag;
}

static void *
mock_replace_virtual(const char *what, uintptr_t slot, uintptr_t expected, void *replacement)
{
	assert(strcmp(what, "MetalContext::warmup_shaders") == 0);
	assert(slot == (uintptr_t)&mock_slot);
	assert(expected == (uintptr_t)orig_warmup);
	replace_calls++;
	if (!allow_replace || *(uintptr_t *)slot != expected) {
		return NULL;
	}
	void *prev = (void *)*(uintptr_t *)slot;
	*(uintptr_t *)slot = (uintptr_t)replacement;
	return prev;
}

#define replace_virtual mock_replace_virtual
#define QC_METAL_WARMUP_SLOT ((uintptr_t)&mock_slot)
#define QC_METAL_WARMUP_SHADERS ((uintptr_t)orig_warmup)

#include "../../../userland/src/sbca_warmup.h"

static void
drain_dispatch(void)
{
	if (mock_dispatch_pending_fn) {
		void (*fn)(void *) = mock_dispatch_pending_fn;
		void *arg = mock_dispatch_pending_arg;
		mock_dispatch_pending_fn = NULL;
		mock_dispatch_pending_arg = NULL;
		fn(arg);
	}
}

int
main(int argc, char **argv)
{
	const char *mode = argc > 1 ? argv[1] : "";
	int ctx_a = 1, ctx_b = 2;

	if (strcmp(mode, "default") == 0) {
		test_bootline = "sbgl=0 sbmtl=1";
		warmup_off_the_main_thread();
		assert(replace_calls == 1);
		assert(mock_slot == warmup_skip);
		mock_slot(&ctx_a, true);
		assert(orig_calls == 0);
		assert(mock_dispatch_async_calls == 0);
	} else if (strcmp(mode, "zero") == 0) {
		test_bootline = "sbgl=0 sbwarm=0 sbmtl=1";
		warmup_off_the_main_thread();
		assert(replace_calls == 0);
		assert(mock_slot == orig_warmup);
	} else if (strcmp(mode, "prefix") == 0) {
		test_bootline = "xsbwarm=1 sbwarm=01";
		warmup_off_the_main_thread();
		assert(replace_calls == 1);
		assert(mock_slot == warmup_skip);
	} else if (strcmp(mode, "suffix") == 0) {
		test_bootline = "sbwarm=10 sbwarm=00";
		warmup_off_the_main_thread();
		assert(replace_calls == 1);
		assert(mock_slot == warmup_skip);
	} else if (strcmp(mode, "badslot") == 0) {
		test_bootline = "sbgl=0";
		allow_replace = false;
		warmup_off_the_main_thread();
		assert(replace_calls == 1);
		assert(mock_slot == orig_warmup);
	} else if (strcmp(mode, "warm1") == 0) {
		test_bootline = "sbgl=0 sbwarm=1 sbmtl=1";
		warmup_off_the_main_thread();
		assert(replace_calls == 1);
		assert(mock_slot == warmup_in_the_background);

		mock_slot(&ctx_a, true);
		assert(orig_calls == 0);
		assert(mock_dispatch_once_calls == 1);
		assert(strcmp(mock_dispatch_queue_label, "sbca.ca-warmup") == 0);
		assert(mock_dispatch_qos == QOS_CLASS_USER_INITIATED);
		assert(mock_dispatch_async_calls == 1);
		assert(strstr(log_buf, "sbwarm=1: CoreAnimation's shader warm-up goes on off") != NULL);

		drain_dispatch();
		assert(orig_calls == 1);
		assert(last_ctx == &ctx_a && last_flag == true);
		assert(strstr(log_buf, "done in 0.25 s") != NULL);

		mock_slot(&ctx_b, false);
		drain_dispatch();
		assert(orig_calls == 2);
		assert(last_ctx == &ctx_b && last_flag == false);
		assert(mock_dispatch_once_calls == 1);
	} else if (strcmp(mode, "warm2") == 0) {
		test_bootline = "sbgl=0 sbwarm=2 sbmtl=1";
		warmup_off_the_main_thread();
		assert(replace_calls == 1);
		assert(mock_slot == warmup_skip);

		mock_slot(&ctx_a, true);
		mock_slot(&ctx_b, false);
		assert(orig_calls == 0);
		assert(mock_dispatch_once_calls == 0);
		assert(mock_dispatch_async_calls == 0);
		assert(strstr(log_buf, "CoreAnimation's shader warm-up skipped") != NULL);
		assert(strstr(log_buf + 1, "skipped") == strstr(log_buf, "skipped"));
	} else {
		fprintf(stderr, "unknown case: %s\n", mode);
		return 2;
	}
	return 0;
}
