/* SPDX-License-Identifier: MIT-0 */
/*
 * swipe [l|r|u|d|lr|ud] [N] [MS] [GAP]: a finger drawn across the screen N times (default lr 6 250 1000: left, right,
 * left ..., each stroke 250 ms, a second apart), posted to the touch queue as the touch screen's driver posts its
 * events (hakios_touch_post(), one every 8 ms, the S6SY761's pace, with the governor's touch boost), so a run can be
 * repeated without a finger. Strokes keep 20% from the edges: from the bottom edge
 * one would go home. Left and right page the home screen; up and down scroll a list. On a thread of its own.
 */
#include <mach/mach_time.h>
#include <kern/clock.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <pexpert/pexpert.h>
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/hakios.exynos_acpm.h>
#include <sys/hakios.input.h>
#include <sys/hakios.xnu.h>

#include "hakios.usb_function.h"
#include "hakios.usb_peers.h"

#define SWIPE_STEP_MS   8
static struct {
	char pattern[3];
	uint32_t count, ms, gap;
} swipe_job;
static volatile uint32_t swipe_running;

static void
swipe_stroke(char dir, uint32_t ms)
{
	uint32_t x0 = 32768, y0 = 32768, x1 = 32768, y1 = 32768, steps = ms / SWIPE_STEP_MS;

	switch (dir) {
	case 'l': x0 = 52428; x1 = 13107; break;       /* 80% to 20% of the width */
	case 'r': x0 = 13107; x1 = 52428; break;
	case 'u': y0 = 45875; y1 = 19660; break;       /* 70% to 30% of the height */
	default: y0 = 19660; y1 = 45875; break;
	}
	steps = steps < 2 ? 2 : steps;
	/* A finger down for the governor, as the chip's own would be: the scion
	 * touch floor holds while it is (gov_policy 2/3/4), so a synthetic run behaves
	 * like a real one; the UP below lets go again */
	hakios_exynos_cpufreq_fingers(1);
	hakios_exynos_cpufreq_touch();
	hakios_touch_post(HAKIOS_TOUCH_DOWN, 0, x0, y0);
	for (uint32_t i = 1; i <= steps; i++) {
		IOSleep(SWIPE_STEP_MS);
		hakios_exynos_cpufreq_touch();
		hakios_touch_post(HAKIOS_TOUCH_MOVE, 0, x0 + (uint32_t)(((int64_t)x1 - x0) * i / steps),
		    y0 + (uint32_t)(((int64_t)y1 - y0) * i / steps));
	}
	IOSleep(SWIPE_STEP_MS);
	hakios_touch_post(HAKIOS_TOUCH_UP, 0, x1, y1);
	hakios_exynos_cpufreq_fingers(0);
}

static void
swipe_thread(__unused void *arg, __unused wait_result_t wr)
{
	size_t kinds = strlen(swipe_job.pattern);
	uint64_t ns;

	for (uint32_t n = 0; n < swipe_job.count; n++) {
		if (n > 0) {
			IOSleep(swipe_job.gap);
		}
		absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
		usb_con("usb: swipe %u of %u: %c at %llu.%03llu s\n", n + 1, swipe_job.count, swipe_job.pattern[n % kinds],
		    ns / NSEC_PER_SEC, (ns / NSEC_PER_MSEC) % 1000);
		swipe_stroke(swipe_job.pattern[n % kinds], swipe_job.ms);
	}
	usb_con("usb: swipe: done\n");
	swipe_running = 0;
}

void
usb_swipe_begin(const char *arg)
{
	thread_t thread;
	size_t k = 0;

	if (swipe_running) {
		usb_con("usb: swipe: one is going on\n");
		return;
	}
	while (*arg == ' ') {
		arg++;
	}
	while (k < 2 && (*arg == 'l' || *arg == 'r' || *arg == 'u' || *arg == 'd')) {
		swipe_job.pattern[k++] = *arg++;
	}
	swipe_job.pattern[k] = 0;
	if (k == 0) {
		strlcpy(swipe_job.pattern, "lr", sizeof(swipe_job.pattern));
	}
	swipe_job.count = usb_console_number(&arg, 6, 1, 1000);
	swipe_job.ms = usb_console_number(&arg, 250, 16, 5000);
	swipe_job.gap = usb_console_number(&arg, 1000, 0, 60000);
	usb_con("usb: swipe %s: %u strokes of %u ms, %u ms apart\n", swipe_job.pattern, swipe_job.count, swipe_job.ms, swipe_job.gap);
	swipe_running = 1;
	if (kernel_thread_start(swipe_thread, NULL, &thread) != KERN_SUCCESS) {
		swipe_running = 0;
		usb_con("usb: swipe: no thread\n");
		return;
	}
	thread_deallocate(thread);
}
