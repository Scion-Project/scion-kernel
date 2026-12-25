/* SPDX-License-Identifier: MIT-0 */
#include "sweep.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct sweep_reason {
	char why[232], example[96];
	enum sweep_end end;
	unsigned count;
};

static struct {
	struct sweep_reason *list;
	unsigned n, room;
	unsigned ends[SWEEP_ENDS];
} sweep;

/* one reason for all functions: without the function's name, what is said to explain it, and numbers */
static void
sweep_plain(const char *why, char *out, size_t room)
{
	const char *function = strstr(why, "function "), *behind = function != NULL ? strstr(function, ": ") : NULL;
	size_t n = 0;

	for (why = behind != NULL ? behind + 2 : why; *why != 0 && strncmp(why, " -- ", 4) != 0 && n + 1 < room; why++) {
		if (!isdigit((unsigned char)*why)) {
			out[n++] = *why;
		} else if (n == 0 || out[n - 1] != '#') {
			out[n++] = '#';
		}
	}
	out[n] = 0;
}

void
sweep_count(const struct sweep_result *result, const char *example)
{
	char why[sizeof(sweep.list[0].why)];
	unsigned i = 0;

	sweep.ends[result->end]++;
	if (result->end == SWEEP_MADE || result->end == SWEEP_NOTHING) {
		return;
	}
	sweep_plain(result->why, why, sizeof(why));
	while (i < sweep.n && (sweep.list[i].end != result->end || strcmp(sweep.list[i].why, why) != 0)) {
		i++;
	}
	if (i == sweep.room) {
		sweep.room = sweep.room * 2u + 32u;
		sweep.list = realloc(sweep.list, sweep.room * sizeof(sweep.list[0]));
	}
	if (i == sweep.n) {
		sweep.n++;
		sweep.list[i] = (struct sweep_reason){ .end = result->end };
		snprintf(sweep.list[i].why, sizeof(sweep.list[i].why), "%s", why);
		snprintf(sweep.list[i].example, sizeof(sweep.list[i].example), "%s", example);
	}
	sweep.list[i].count++;
}

static int
sweep_more(const void *a, const void *b)
{
	const struct sweep_reason *x = a, *y = b;

	return x->count != y->count ? (x->count < y->count) - (x->count > y->count) : strcmp(x->why, y->why);
}

void
sweep_reasons(void)
{
	printf("all");
	for (unsigned i = 0; i < SWEEP_ENDS; i++) {
		printf(" %s=%u", sweep_end_name((enum sweep_end)i), sweep.ends[i]);
	}
	printf("\n");
	qsort(sweep.list, sweep.n, sizeof(sweep.list[0]), sweep_more);
	for (unsigned i = 0; i < sweep.n; i++) {
		printf("why %5u %-7s %s (%s)\n", sweep.list[i].count, sweep_end_name(sweep.list[i].end), sweep.list[i].why, sweep.list[i].example);
	}
}
