/* SPDX-License-Identifier: MIT-0 */
/*
 * Suspend to idle, the part that is the same whatever the phone: every core waits, nothing loses its power, and one core looks at a
 * few lines from time to time until one of them, or the clock, wakes the phone. This file says when a sleep may begin, which line
 * woke it, and how long the next wait is. It reads and writes nothing: its caller gives it the lines' levels.
 *
 * What it guards against:
 *   a sleep that hides a call   a line on which a chip asks for the kernel (the modem's) must be quiet before a sleep begins
 *   a line that is stuck        one that was already at its waking level when the sleep began wakes nothing until it has let go;
 *                               otherwise a key held down, or a pad nobody drives, ends every sleep at once
 *   a wrong reading             a waking level counts when the next look, a few ms later, agrees. While the caller says that the
 *                               lines' controller does not answer, nothing wakes but the clock, and those looks are counted
 *   a sleep nobody ends         there is always an end by the clock
 * Plain C; tools/s2idle_test.c. docs/pixel10-sleep.md.
 */
#ifndef HAKIOS_S2IDLE_H
#define HAKIOS_S2IDLE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define S2IDLE_LINES            8u
#define S2IDLE_LOOK_MS          50u     /* a key held for a tenth of a second is seen, with the look that confirms it */
#define S2IDLE_CONFIRM_MS       5u

struct s2idle_line {
	const char *name;
	bool wakes_at;                  /* the level at which it asks */
	bool holds;                     /* while it asks, no sleep begins: whoever asks is owed an answer first */
};

/* why a look ended the sleep, or did not */
enum s2idle_end {
	S2IDLE_SLEEPS = 0,
	S2IDLE_LINE,                    /* struct s2idle's .by says which */
	S2IDLE_CLOCK                    /* its time was up */
};

struct s2idle {
	const struct s2idle_line *line;
	uint32_t lines;
	uint32_t armed;                 /* the lines that were seen quiet since the sleep began: only these wake */
	uint32_t asked;                 /* the armed lines that asked at the last look */
	uint32_t by;                    /* the line that ended it */
	uint32_t silent;                /* looks at which the controller did not answer */
	uint64_t until_ms;
};

/* the lines that ask, from their levels, a bit each */
static inline uint32_t
s2idle_asking(const struct s2idle_line *line, uint32_t lines, uint32_t levels)
{
	uint32_t asking = 0;

	for (uint32_t i = 0; i < lines && i < S2IDLE_LINES; i++) {
		if ((levels >> i & 1) == line[i].wakes_at) {
			asking |= 1u << i;
		}
	}
	return asking;
}

/* NULL: a sleep may begin; otherwise the name of what is owed an answer */
static inline const char *
s2idle_refuse(const struct s2idle_line *line, uint32_t lines, uint32_t levels)
{
	uint32_t asking = s2idle_asking(line, lines, levels);

	for (uint32_t i = 0; i < lines && i < S2IDLE_LINES; i++) {
		if (line[i].holds && (asking >> i & 1) != 0) {
			return line[i].name;
		}
	}
	return NULL;
}

/* a sleep of at most `for_ms`, which is not 0; false if there is no such sleep */
static inline bool
s2idle_begin(struct s2idle *s, const struct s2idle_line *line, uint32_t lines, uint32_t levels, uint64_t now_ms, uint64_t for_ms)
{
	if (lines == 0 || lines > S2IDLE_LINES || for_ms == 0 || s2idle_refuse(line, lines, levels) != NULL) {
		return false;
	}
	*s = (struct s2idle){ .line = line, .lines = lines, .until_ms = now_ms + for_ms };
	s->armed = ((1u << lines) - 1) & ~s2idle_asking(line, lines, levels);
	return true;
}

/* a look, at which the lines were `levels`, if their controller answered */
static inline enum s2idle_end
s2idle_look(struct s2idle *s, bool answered, uint32_t levels, uint64_t now_ms)
{
	if (answered) {
		uint32_t asking = s2idle_asking(s->line, s->lines, levels), sure = asking & s->asked;

		for (uint32_t i = 0; i < s->lines; i++) {
			if ((sure >> i & 1) != 0) {
				s->by = i;
				return S2IDLE_LINE;
			}
		}
		s->asked = asking & s->armed;
		s->armed |= ((1u << s->lines) - 1) & ~asking;
	} else {
		s->asked = 0;
		s->silent++;
	}
	return now_ms >= s->until_ms ? S2IDLE_CLOCK : S2IDLE_SLEEPS;
}

/* until the next look: short while a line that asked waits for the look that confirms it, and never past the end */
static inline uint32_t
s2idle_wait_ms(const struct s2idle *s, uint64_t now_ms)
{
	uint32_t wait = s->asked != 0 ? S2IDLE_CONFIRM_MS : S2IDLE_LOOK_MS;

	if (now_ms >= s->until_ms) {
		return 0;
	}
	return s->until_ms - now_ms < wait ? (uint32_t)(s->until_ms - now_ms) : wait;
}

#endif /* HAKIOS_S2IDLE_H */
