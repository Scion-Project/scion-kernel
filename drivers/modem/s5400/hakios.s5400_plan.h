/* SPDX-License-Identifier: MIT-0 */
/*
 * hakios.s5400_plan.h: how far each s5400=N goes, and the order and the waits of the modem's lines. Plain C, no kernel headers:
 * tools/modem/s5400-codec-test.sh. The order is Google's published kernel module's (GPL, read as facts); the lines' places are
 * the phone's device tree's (hakios.s5400_hw.c).
 */
#ifndef HAKIOS_S5400_PLAN_H
#define HAKIOS_S5400_PLAN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define S5400_STEPS             8

struct s5400_plan {
	bool files;                             /* everything the start needs, read and checked */
	bool power;                             /* the modem's lines driven: with s5400_power=1 only */
	bool image;                             /* its boot loader handed to it: from here on it runs code */
	bool load;                              /* the rest of its image and the phone's NV files, up to "ready for messages" */
	bool stay;                              /* it is left running and served */
	bool gnss;                              /* the GPS chip's firmware given to it */
	bool radio;                             /* it may transmit: with s5400_radio=1 only */
};

/* s5400=N; false: no such step, and nothing is done */
static inline bool
s5400_plan(uint32_t step, struct s5400_plan *plan)
{
	if (step < 1 || step > S5400_STEPS) {
		return false;
	}
	*plan = (struct s5400_plan){ .files = step >= 2, .power = step >= 3, .image = step >= 4, .load = step >= 5, .stay = step >= 6,
		.gnss = step >= 7, .radio = step >= 8 };
	return true;
}

enum s5400_line {
	S5400_CP_PWR_ON, S5400_NRESET, S5400_CP_WRST_N, S5400_PM_WRST_N, S5400_PARTIAL_RST_N,   /* power and resets */
	S5400_AP_WAKES_CP, S5400_AP_ACTIVE, S5400_DUMP,                                         /* said to it */
	S5400_CP_WAKES_AP, S5400_CP_ACTIVE, S5400_CP_WRST_SEEN,                                 /* said by it */
	S5400_LINES
};
#define S5400_LINES_DRIVEN      S5400_CP_WAKES_AP

struct s5400_line_step {
	uint8_t line;                           /* enum s5400_line */
	bool high;
	uint16_t then_ms;
};

static const struct s5400_line_step s5400_lines_off[] = {
	{ S5400_AP_WAKES_CP, true, 10 },
	{ S5400_AP_WAKES_CP, false, 0 },
	{ S5400_NRESET, false, 0 },
	{ S5400_CP_WRST_N, false, 0 },
	{ S5400_CP_PWR_ON, false, 30 },
	{ S5400_PM_WRST_N, false, 50 },
};
#define S5400_OFF_STEPS         (sizeof(s5400_lines_off) / sizeof(s5400_lines_off[0]))

/* before s5400_lines_off, which every start begins with */
static const struct s5400_line_step s5400_lines_before[] = {
	{ S5400_AP_ACTIVE, true, 0 },
	{ S5400_DUMP, false, 0 },
	{ S5400_PARTIAL_RST_N, true, 0 },
};
#define S5400_BEFORE_STEPS      (sizeof(s5400_lines_before) / sizeof(s5400_lines_before[0]))

static const struct s5400_line_step s5400_lines_on[] = {
	{ S5400_PM_WRST_N, true, 10 },
	{ S5400_CP_PWR_ON, true, 10 },
	{ S5400_NRESET, true, 10 },
	{ S5400_CP_WRST_N, true, 0 },
};
#define S5400_ON_STEPS          (sizeof(s5400_lines_on) / sizeof(s5400_lines_on[0]))

/* waits of the start, in milliseconds */
#define S5400_ROM_MS            200             /* from the lines to the ROM's first link */
#define S5400_STAGE_POLL_MS     20
#define S5400_STAGE_POLLS       200
#define S5400_WAKE_POLLS        200             /* the same steps, for its wake line after the boot loader */
#define S5400_ANSWER_MS         2000            /* one answer of the download */
#define S5400_READY_MS          15000           /* from the download's end to "ready for messages" */
#define S5400_WAKE_MS           5
#define S5400_IDLE_MS           30              /* its wake line low for this long before the link goes */
#define S5400_CRASH_MS          5000            /* for its word that it has stopped */
#define S5400_CP_OFF_MS         3000            /* for its "I run" line before its lines go: not in the middle of its start */

#endif /* HAKIOS_S5400_PLAN_H */
