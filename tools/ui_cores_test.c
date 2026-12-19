/* SPDX-License-Identifier: MIT-0 */
/*
 * tools/ui_cores_test.c: drivers/power/exynos/hakios.ui_cores.h on a computer, under the address and undefined-behaviour
 * sanitizers (tools/ui-cores-test.sh). Which cores the scheduler is offered while the interface is in use.
 *
 * What is checked:
 *   - mode 0 (and any unknown mode) gives the caller's mask back, whatever the inputs;
 *   - mode 2 never offers cpu0 and changes no other bit;
 *   - mode 1 drops cpu0 in the look that sees the interface in use, keeps it dropped for UICORES_LINGER_MS after the last
 *     such look and offers it again at that moment; before any use it offers cpu0;
 *   - no mode ever gives back a mask without a core other than cpu0 unless the caller's had none;
 *   - a random walk of 200000 looks against a model of the rule.
 */
#include <stdint.h>
#include <stdio.h>

#include "../drivers/power/exynos/hakios.ui_cores.h"

static unsigned long checks, failures;

#define CHECK(cond, ...) do { checks++; if (!(cond)) { if (failures++ < 40) { printf("FAIL %s:%d: ", __FILE__, __LINE__); \
	printf(__VA_ARGS__); printf("\n"); } } } while (0)

static uint32_t seed = 4242;

static uint32_t
rnd(void)
{
	seed = seed * 1103515245u + 12345u;
	return seed >> 8;
}

static void
modes_fixed(void)
{
	static const uint32_t bases[] = { 0xf1, 0xff, 0x31, 0xf0, 0x1, 0x0, 0x11 };

	for (unsigned i = 0; i < sizeof(bases) / sizeof(bases[0]); i++) {
		for (int use = 0; use < 2; use++) {
			struct uicores_state s = { 0 };
			uint32_t b = bases[i];

			CHECK(uicores_mask(UICORES_OFFERED, b, use, 1000, &s) == b, "mode 0 base %#x use %d", b, use);
			CHECK(uicores_mask(7, b, use, 1000, &s) == b, "unknown mode base %#x use %d", b, use);
			uint32_t m = uicores_mask(UICORES_OFF_ALWAYS, b, use, 1000, &s);
			if ((b & ~UICORES_CPU0) != 0) {
				CHECK(m == (b & ~UICORES_CPU0), "mode 2 base %#x gave %#x", b, m);
			} else {
				CHECK(m == b, "mode 2 base %#x (no other core) gave %#x", b, m);
			}
		}
	}
}

static void
in_use_rule(void)
{
	struct uicores_state s = { 0 };
	uint64_t t = 50000;

	CHECK(uicores_mask(UICORES_OFF_IN_USE, 0xf1, false, 10, &s) == 0xf1, "mode 1 before any use drops cpu0 (boot)");
	CHECK(uicores_mask(UICORES_OFF_IN_USE, 0xf1, false, t, &s) == 0xf1, "mode 1 before any use drops cpu0");
	CHECK(uicores_mask(UICORES_OFF_IN_USE, 0xf1, true, t, &s) == 0xf0, "mode 1 keeps cpu0 in the look in use");
	CHECK(uicores_mask(UICORES_OFF_IN_USE, 0xf1, false, t + 1, &s) == 0xf0, "mode 1 gives cpu0 back at once");
	CHECK(uicores_mask(UICORES_OFF_IN_USE, 0xf1, false, t + UICORES_LINGER_MS - 1, &s) == 0xf0,
	    "mode 1 gives cpu0 back before the linger");
	CHECK(uicores_mask(UICORES_OFF_IN_USE, 0xf1, false, t + UICORES_LINGER_MS, &s) == 0xf1,
	    "mode 1 does not give cpu0 back at the linger's end");
	CHECK(uicores_mask(UICORES_OFF_IN_USE, 0x1, true, t + 2000, &s) == 0x1, "mode 1 left the scheduler nothing");
	CHECK(UICORES_LINGER_MS >= 100 && UICORES_LINGER_MS <= 2000, "linger %u ms out of a sane range", UICORES_LINGER_MS);
}

static void
random_walk(void)
{
	struct uicores_state s = { 0 };
	uint64_t now = 0, last = 0;
	int seen = 0;

	for (int i = 0; i < 200000; i++) {
		uint32_t mode = rnd() % 4, base = (rnd() & 0xff) | ((rnd() & 1) ? 0xf0 : 0);
		int use = (rnd() % 5) == 0;

		now += 1 + rnd() % 120;
		if (use) {
			last = now;
			seen = 1;
		}
		uint32_t m = uicores_mask(mode, base, use, now, &s);
		int drop = (base & ~UICORES_CPU0) != 0 &&
		    (mode == UICORES_OFF_ALWAYS || (mode == UICORES_OFF_IN_USE && seen && now - last < UICORES_LINGER_MS));
		CHECK(m == (drop ? base & ~UICORES_CPU0 : base), "walk %d mode %u base %#x use %d gave %#x", i, mode, base, use, m);
		CHECK((m & ~base) == 0, "walk %d added a core: base %#x gave %#x", i, base, m);
		CHECK(m != 0 || base == 0, "walk %d left nothing from %#x", i, base);
	}
}

int
main(void)
{
	modes_fixed();
	in_use_rule();
	random_walk();
	printf("ui-cores: %lu checks, %lu failures\n", checks, failures);
	return failures != 0;
}
