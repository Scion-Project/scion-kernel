/* SPDX-License-Identifier: MIT-0 */
/*
 * Metal libraries through the whole compiler, function by function: how many come out as programs of the core, and why the
 * others do not. The libraries are the caller's and stay where they are: what is said of them is names and counts.
 */
#ifndef PVR_SWEEP_H
#define PVR_SWEEP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* -- what became of one -- */

enum sweep_end { SWEEP_MADE, SWEEP_REFUSED, SWEEP_CRASHED, SWEEP_SLOW, SWEEP_NOTHING /* no code to compile */, SWEEP_ENDS };

struct sweep_result {
	enum sweep_end end;
	char stage;                     /* v, f, k, l (a visible function), - */
	uint32_t ms;                    /* that it took */
	uint32_t words, temps, shareds, scratch;        /* of a program */
	char why[232];
};

const char *sweep_end_name(enum sweep_end end);

/* `made` in a process of its own, which a crash or `seconds` end and nothing else. What it prints goes into ->why */
typedef void sweep_work(void *with, struct sweep_result *result);
void sweep_alone(sweep_work *work, void *with, unsigned seconds, struct sweep_result *result);

/* -- a function on its own -- */

struct mm_device;
struct mm_air_library;

struct sweep_function {
	struct mm_device *device;
	const struct mm_air_library *library;
	unsigned index;
};

/* with a state its own interface asks for: a format for each target and attribute, four components, nothing blended */
void sweep_function(void *with, struct sweep_result *result);

/* -- reasons, counted -- */

void sweep_count(const struct sweep_result *result, const char *example);
void sweep_reasons(void);

#endif /* PVR_SWEEP_H */
