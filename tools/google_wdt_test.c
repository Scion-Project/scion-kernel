/* SPDX-License-Identifier: MIT-0 */
/* drivers/soc/lga/watchdog/hakios.google_wdt.h against a model of the block: tools/google-wdt-test.sh */
#include <stdio.h>
#include <string.h>
#include "hakios.google_wdt.h"

static int checks;
#define CHECK(x) do { checks++; if (!(x)) { printf("line %d: %s\n", __LINE__, #x); return 1; } } while (0)

struct block {
	uint32_t id, control, value;
	int open, dead_key, no_enable, no_action, stuck;       /* the last four: ways the block may be broken */
	int writes, refused, resets, irqs;
};

static uint32_t
rd(void *c, uint32_t off)
{
	struct block *b = c;
	switch (off) {
	case 0x00: return b->id;
	case 0x08: return b->control | (b->open ? 4u : 0);
	case 0x0c: return b->value;
	default: return 0xffffffffu;
	}
}

static void
wr(void *c, uint32_t off, uint32_t v)
{
	struct block *b = c;
	b->writes++;
	if (off == 0x10) {
		b->open = v == 0xc0ffeeu && !b->dead_key;
	} else if (!b->open || (off != 0x08 && off != 0x0c)) {
		b->refused++;
	} else if (off == 0x0c) {
		b->value = v;
	} else {
		uint32_t was = b->control;
		b->control = v & ~4u;
		if (b->no_enable) { b->control &= ~1u; }
		if (b->no_action) { b->control &= ~8u; }
		if (b->stuck) { b->control |= was & 1u; }
		if ((b->control & 1u) && b->value < 38400u) { b->resets++; }    /* enabled on what was left: under 1 ms */
	}
}

static void
pass_ms(struct block *b, uint32_t ms)
{
	uint64_t ticks = (uint64_t)ms * 38400u;
	if (!(b->control & 1u)) { return; }
	if (ticks >= b->value) {
		b->value = 0;
		if (b->control & 8u) { b->resets++; } else { b->irqs++; }
		b->control &= ~1u;
	} else {
		b->value -= (uint32_t)ticks;
	}
}

int
main(void)
{
	const struct block good = { .id = 0x574454u };
	struct block b;
	struct gwdt w = { rd, wr, &b, 0 };

	/* every time allowed: alive just before it, reset just after, and not reset while fed */
	for (uint32_t s = 10; s <= 100; s++) {
		b = good;
		CHECK(gwdt_arm(&w, s) == 0 && b.refused == 0 && !b.open);
		pass_ms(&b, s * 1000 - 1);
		CHECK(b.resets == 0 && b.irqs == 0);
		pass_ms(&b, 2);
		CHECK(b.resets == 1 && b.irqs == 0);

		b = good;
		CHECK(gwdt_arm(&w, s) == 0);
		for (int i = 0; i < 400; i++) {
			pass_ms(&b, s * 250);
			gwdt_feed(&w);
			CHECK(b.resets == 0 && b.refused == 0 && !b.open);
		}
		pass_ms(&b, s * 1000 + 1);
		CHECK(b.resets == 1);
	}
	/* times refused: nothing is written, and a feed writes nothing either */
	static const uint32_t bad[] = { 0, 1, 9, 101, 111, 112, 0xffffffffu };
	for (unsigned i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
		b = good;
		CHECK(gwdt_arm(&w, bad[i]) != 0 && b.writes == 0);
		gwdt_feed(&w);
		CHECK(b.writes == 0);
	}
	/* another block, or none, at the address: not written to */
	b = good; b.id = 0;
	CHECK(gwdt_arm(&w, 30) != 0 && b.writes == 0);
	b = good; b.id = 0xffffffffu;
	CHECK(gwdt_arm(&w, 30) != 0 && b.writes == 0);
	/* the key not taken: neither register is tried, and it is not fed */
	b = good; b.dead_key = 1;
	CHECK(gwdt_arm(&w, 30) != 0 && b.refused == 0);
	b.writes = 0;
	gwdt_feed(&w);
	CHECK(b.writes == 0);
	/* left running by the boot loader, about to end, as an interrupt: taken over, its other bits kept */
	b = good; b.control = 1u | 0x10u; b.value = 5;
	CHECK(gwdt_arm(&w, 30) == 0 && b.resets == 0 && b.control == (1u | 8u | 0x10u) && b.value == 30u * 38400000u);
	/* stopped by the shim with little left */
	b = good; b.value = 5;
	CHECK(gwdt_arm(&w, 30) == 0 && b.resets == 0);
	/* it does not start; it starts with the wrong end: said, stopped, and no longer fed */
	b = good; b.no_enable = 1;
	CHECK(gwdt_arm(&w, 30) != 0 && !(b.control & 1u) && !b.open && w.reload == 0);
	b = good; b.no_action = 1;
	CHECK(gwdt_arm(&w, 30) != 0 && !(b.control & 1u) && !b.open && w.reload == 0);
	b = good; b.no_action = b.stuck = 1;
	const char *stuck = gwdt_arm(&w, 30);
	CHECK(stuck != 0 && strstr(stuck, "nor stop") != 0);
	/* stopped: no end however long, and a late feed does not start it */
	b = good;
	CHECK(gwdt_arm(&w, 30) == 0 && gwdt_stop(&w) == 1 && !b.open && b.refused == 0);
	b.writes = 0;
	gwdt_feed(&w);
	pass_ms(&b, 1000000);
	CHECK(b.resets == 0 && b.irqs == 0 && b.writes == 0);
	b = good; b.stuck = 1;
	CHECK(gwdt_arm(&w, 30) == 0 && gwdt_stop(&w) == 0);
	printf("google-wdt-test: %d checks passed\n", checks);
	return 0;
}
