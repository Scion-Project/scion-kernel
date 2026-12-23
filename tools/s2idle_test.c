/* SPDX-License-Identifier: MIT-0 */
/*
 * drivers/power/suspend/hakios.s2idle.h and lga/hakios.lga_wake.h on a computer: whole sleeps of the Pixel 10's five lines, played in a
 * model whose lines change at times the scene gives, and the same looks a kernel's loop would take. tools/s2idle-test.sh.
 */
#include <stdio.h>
#include <string.h>
#include "hakios.lga_keys.h"
#include "hakios.lga_wake.h"

static unsigned checks, failed;
#define CHECK(x) do { checks++; if (!(x)) { failed++; printf("s2idle_test:%d: %s\n", __LINE__, #x); } } while (0)

enum { POWER = 1, DOWN = 2, UP = 4, MODEM = 8, WIFI = 16, REST = POWER | DOWN | UP };
#define NOW     5000000000ull   /* past 32 bits */

#define SILENT  32u             /* the controller does not answer */

struct change {
	uint32_t at_ms, levels;
};

struct night {
	enum s2idle_end end;
	uint64_t ms;
	uint32_t looks;
	struct s2idle s;
};

static uint32_t
levels_at(const struct change *c, unsigned n, uint64_t ms)
{
	uint32_t levels = c[0].levels;
	for (unsigned i = 0; i < n && c[i].at_ms <= ms; i++) {
		levels = c[i].levels;
	}
	return levels;
}

static struct night
sleep_through(const struct change *c, unsigned n, uint64_t for_ms)
{
	struct night r = { 0 };

	CHECK(s2idle_begin(&r.s, lga_wake_line, LGA_WAKES, c[0].levels, NOW, for_ms));
	do {
		uint32_t wait = s2idle_wait_ms(&r.s, NOW + r.ms);
		CHECK(wait > 0 && wait <= 50);
		if (wait == 0) {
			break;
		}
		r.ms += wait;
		r.looks++;
		uint32_t levels = levels_at(c, n, r.ms);
		r.end = s2idle_look(&r.s, (levels & SILENT) == 0, levels & 31, NOW + r.ms);
	} while (r.end == S2IDLE_SLEEPS && r.looks < 100000);
	return r;
}
#define SLEEP(for_ms, ...) sleep_through((const struct change[]){ __VA_ARGS__ }, \
	sizeof((const struct change[]){ __VA_ARGS__ }) / sizeof(struct change), for_ms)

static void
the_lines(void)
{
	CHECK(lga_wake_pad[0] == lga_key_wiring[LGA_KEY_POWER].pad && lga_wake_pad[1] == lga_key_wiring[LGA_KEY_VOLUME_DOWN].pad);
	CHECK(lga_wake_pad[2] == lga_key_wiring[LGA_KEY_VOLUME_UP].pad && lga_wake_pad[3] == 0x19 && lga_wake_pad[4] == 0x20);
	CHECK(s2idle_asking(lga_wake_line, LGA_WAKES, REST) == 0);
	CHECK(s2idle_asking(lga_wake_line, LGA_WAKES, MODEM | WIFI) == 31);
	CHECK(s2idle_asking(lga_wake_line, LGA_WAKES, REST | WIFI) == WIFI);
}

/* the levels from the pads, and a controller that is not there */
static void
the_pads(void)
{
	struct lga_pad_state pad[LGA_WAKES] = { { 0 } };
	uint32_t levels;

	CHECK(!lga_wake_levels(pad, &levels));
	for (uint32_t v = 0; v < 32; v++) {
		for (uint32_t i = 0; i < LGA_WAKES; i++) {
			pad[i] = (struct lga_pad_state){ .function = 1, .pull = 2, .level = (v >> i & 1) != 0 };
		}
		CHECK(lga_wake_levels(pad, &levels) && levels == v);
		pad[v % LGA_WAKES].function = UINT32_MAX;
		CHECK(!lga_wake_levels(pad, &levels));
	}
	for (uint32_t i = 0; i < LGA_WAKES; i++) {
		memset(pad, 0, sizeof(pad));
		pad[i].function = 1;
		CHECK(lga_wake_levels(pad, &levels) && levels == 0);
		memset(pad, 0, sizeof(pad));
		pad[i].pull = 1;
		CHECK(lga_wake_levels(pad, &levels) && levels == 0);
		memset(pad, 0, sizeof(pad));
		pad[i].level = true;
		CHECK(lga_wake_levels(pad, &levels) && levels == 1u << i);
	}
}

static void
what_begins(void)
{
	struct s2idle s;

	CHECK(s2idle_refuse(lga_wake_line, LGA_WAKES, REST) == NULL);
	CHECK(s2idle_refuse(lga_wake_line, LGA_WAKES, DOWN | UP) == NULL);
	CHECK(s2idle_refuse(lga_wake_line, LGA_WAKES, REST | WIFI) == NULL);
	CHECK(strcmp(s2idle_refuse(lga_wake_line, LGA_WAKES, REST | MODEM), "the modem") == 0);
	CHECK(!s2idle_begin(&s, lga_wake_line, LGA_WAKES, REST | MODEM, NOW, 1000));
	CHECK(!s2idle_begin(&s, lga_wake_line, LGA_WAKES, REST, NOW, 0));
	CHECK(!s2idle_begin(&s, lga_wake_line, 0, REST, NOW, 1000));
	CHECK(!s2idle_begin(&s, lga_wake_line, S2IDLE_LINES + 1, REST, NOW, 1000));
}

static void
what_wakes(void)
{
	struct night r = SLEEP(60000, { 0, REST });
	CHECK(r.end == S2IDLE_CLOCK && r.ms == 60000 && r.looks == 1200 && r.s.silent == 0);
	r = SLEEP(1010, { 0, REST });
	CHECK(r.end == S2IDLE_CLOCK && r.ms == 1010);
	for (uint32_t i = 0; i < LGA_WAKES; i++) {
		r = SLEEP(60000, { 0, REST }, { 10001, REST ^ 1u << i });
		CHECK(r.end == S2IDLE_LINE && r.s.by == i && r.ms == 10055);
	}
	/* a key pressed for a tenth of a second, wherever between two looks it falls */
	for (uint32_t at = 1000; at < 1050; at++) {
		r = SLEEP(60000, { 0, REST }, { at, DOWN | UP }, { at + 100, REST });
		CHECK(r.end == S2IDLE_LINE && r.s.by == 0);
	}
	/* two at once: the first of the list */
	r = SLEEP(60000, { 0, REST }, { 70, POWER | DOWN | MODEM });
	CHECK(r.end == S2IDLE_LINE && r.s.by == 2);
	/* the line wins over the clock when both are due */
	r = SLEEP(105, { 0, REST }, { 100, REST | WIFI });
	CHECK(r.end == S2IDLE_LINE && r.s.by == 4 && r.ms == 105);
}

static void
what_does_not_wake(void)
{
	/* one look alone: a pulse, a wrong reading */
	struct night r = SLEEP(1000, { 0, REST }, { 100, REST | MODEM }, { 103, REST }, { 300, REST | WIFI }, { 304, REST });
	CHECK(r.end == S2IDLE_CLOCK && r.ms == 1000);
	/* the same line twice, with a quiet look between */
	r = SLEEP(1000, { 0, REST }, { 100, REST | WIFI }, { 103, REST }, { 205, REST | WIFI }, { 208, REST });
	CHECK(r.end == S2IDLE_CLOCK && r.ms == 1000);
	/* two looks that asked, but not of the same line */
	r = SLEEP(1000, { 0, REST }, { 100, REST | MODEM }, { 103, REST | WIFI }, { 109, REST });
	CHECK(r.end == S2IDLE_CLOCK);
	/* a line that asked from the start, for ever */
	r = SLEEP(1000, { 0, REST | WIFI });
	CHECK(r.end == S2IDLE_CLOCK && r.ms == 1000 && r.looks == 20);
	/* ... that lets go, and asks again */
	r = SLEEP(60000, { 0, DOWN | UP }, { 500, REST }, { 900, DOWN | UP });
	CHECK(r.end == S2IDLE_LINE && r.s.by == 0 && r.ms == 905);
	/* ... while another wakes as always */
	r = SLEEP(60000, { 0, REST | WIFI }, { 500, REST | WIFI | MODEM });
	CHECK(r.end == S2IDLE_LINE && r.s.by == 3 && r.ms == 505);
	/* a controller that goes away, either way, for a while: no line wakes, none is armed by it, and it is counted */
	r = SLEEP(1000, { 0, REST }, { 200, SILENT }, { 300, REST }, { 400, SILENT | 31 }, { 500, REST });
	CHECK(r.end == S2IDLE_CLOCK && r.s.silent == 4);
	r = SLEEP(1000, { 0, REST | WIFI }, { 200, SILENT }, { 300, REST | WIFI });
	CHECK(r.end == S2IDLE_CLOCK && r.s.silent == 2);
	/* silence between two readings that asked: they are not two in a row */
	r = SLEEP(230, { 0, REST }, { 200, REST | MODEM }, { 203, SILENT }, { 230, REST | MODEM });
	CHECK(r.end == S2IDLE_CLOCK && r.ms == 230);
	/* ... and it still wakes once it was seen twice */
	r = SLEEP(60000, { 0, REST }, { 200, REST | MODEM }, { 203, SILENT }, { 230, REST | MODEM });
	CHECK(r.end == S2IDLE_LINE && r.s.by == 3 && r.ms == 260);
}

int
main(void)
{
	the_lines();
	the_pads();
	what_begins();
	what_wakes();
	what_does_not_wake();
	printf("s2idle_test: %u checks, %u failed\n", checks, failed);
	return failed != 0;
}
