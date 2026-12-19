/* SPDX-License-Identifier: MIT-0 */
/* Host test of drivers/power/exynos/hakios.amp_policy.h (tools/amp-policy-test.sh). */
#include <stdio.h>
#include <stdlib.h>
#include "../drivers/power/exynos/hakios.amp_policy.h"

static int failures;

#define CHECK(cond, ...) do { \
	if (!(cond)) { \
		failures++; \
		printf("FAIL %s:%d: ", __FILE__, __LINE__); \
		printf(__VA_ARGS__); \
		printf("\n"); \
	} \
} while (0)

static const char *mode_name[] = { "symmetric", "qos", "qos-default-e", "qos-ui-p" };

static void
test_homes(void)
{
	/* per mode, the home of FIXPRI FG IN DF UT BG */
	static const uint32_t want[AMP_MODE_MAX + 1][AMP_BUCKETS] = {
		{ AMP_P, AMP_P, AMP_P, AMP_P, AMP_P, AMP_P },
		{ AMP_P, AMP_P, AMP_P, AMP_P, AMP_E, AMP_E },
		{ AMP_P, AMP_P, AMP_P, AMP_E, AMP_E, AMP_E },
		{ AMP_P, AMP_P, AMP_P, AMP_P, AMP_E, AMP_E },
	};
	for (uint32_t m = 0; m <= AMP_MODE_MAX; m++) {
		for (uint32_t b = 0; b < AMP_BUCKETS; b++) {
			CHECK(amp_home(m, b) == want[m][b], "%s bucket %u home %u, want %u", mode_name[m], b,
			    amp_home(m, b), want[m][b]);
		}
	}
	/* the interface's thread groups: every bucket on the M3s in mode 3 only; the others as amp_home() */
	for (uint32_t m = 0; m <= AMP_MODE_MAX + 1; m++) {
		for (uint32_t b = 0; b < AMP_BUCKETS; b++) {
			uint32_t ui = amp_home_tg(m, true, b), other = amp_home_tg(m, false, b);
			CHECK(other == amp_home(m, b), "mode %u bucket %u: a non-interface group off amp_home()", m, b);
			CHECK(ui == (m == AMP_MODE_QOS_UI_P ? AMP_P : amp_home(m, b)), "mode %u bucket %u: interface group home %u",
			    m, b, ui);
		}
	}
	CHECK(amp_home_tg(AMP_MODE_QOS_UI_P, false, AMP_BUCKET_BG) == AMP_E, "qos-ui-p: daemon background not on E");
	/* an unknown mode is symmetric */
	for (uint32_t b = 0; b < AMP_BUCKETS; b++) {
		CHECK(amp_home(7, b) == AMP_P, "mode 7 bucket %u not symmetric", b);
	}
}

static void
test_edges(void)
{
	for (uint32_t m = 0; m <= AMP_MODE_MAX + 1; m++) {
		for (uint32_t s = 0; s < 2; s++) {
			for (uint32_t d = 0; d < 2; d++) {
				for (uint32_t b = 0; b < AMP_BUCKETS; b++) {
					struct amp_edge e = amp_edge(m, b, s, d);
					if (s == d) {
						CHECK(e.allowed && e.steal && e.weight == 0, "mode %u bucket %u: own cluster not free", m, b);
					}
					if (m == AMP_MODE_SYMMETRIC || m > AMP_MODE_MAX) {
						CHECK(e.allowed && e.steal && e.weight == 0, "mode %u bucket %u %u->%u not free", m, b, s, d);
					}
					if (!e.allowed) {
						CHECK(!e.steal, "mode %u bucket %u %u->%u: steal without placement", m, b, s, d);
					}
					/* XNU's Edge scheduler requires that a lower QoS is never less strict than a higher one */
					if (b > 0) {
						struct amp_edge up = amp_edge(m, b - 1, s, d);
						CHECK(!(e.allowed && !up.allowed), "mode %u %u->%u: bucket %u allowed, %u not", m, s, d, b, b - 1);
						CHECK(!(e.steal && !up.steal), "mode %u %u->%u: bucket %u steals, %u not", m, s, d, b, b - 1);
					}
				}
			}
		}
	}
	for (uint32_t m = AMP_MODE_QOS; m <= AMP_MODE_MAX; m++) {
		/* background never reaches the M3s */
		struct amp_edge bg = amp_edge(m, AMP_BUCKET_BG, AMP_E, AMP_P);
		CHECK(!bg.allowed && !bg.steal, "%s: background may spill up", mode_name[m]);
		/* utility may, but only by the weight */
		struct amp_edge ut = amp_edge(m, AMP_BUCKET_UT, AMP_E, AMP_P);
		CHECK(ut.allowed && ut.weight == AMP_SPILL_WEIGHT, "%s: utility spill up %d/%u", mode_name[m], ut.allowed, ut.weight);
		/* the interface spills to the A55s only by the weight */
		struct amp_edge fg = amp_edge(m, AMP_BUCKET_FG, AMP_P, AMP_E);
		CHECK(fg.allowed && fg.weight == AMP_SPILL_WEIGHT, "%s: foreground spill down %d/%u", mode_name[m], fg.allowed,
		    fg.weight);
		/* every bucket can leave its home cluster unless it is background */
		for (uint32_t b = 0; b < AMP_BUCKETS; b++) {
			uint32_t h = amp_home(m, b);
			struct amp_edge out = amp_edge(m, b, h, h ^ 1u);
			CHECK(out.allowed == (b != AMP_BUCKET_BG), "%s bucket %u: out of home %d", mode_name[m], b, out.allowed);
			if (out.allowed) {
				CHECK(out.weight == AMP_SPILL_WEIGHT, "%s bucket %u: leaves home with weight %u", mode_name[m], b,
				    out.weight);
			}
		}
	}
	/* default QoS: P in mode 1, E (spilling up) in mode 2 */
	CHECK(amp_edge(AMP_MODE_QOS, AMP_BUCKET_DF, AMP_E, AMP_P).weight == 0, "qos: default not free back to P");
	CHECK(amp_edge(AMP_MODE_QOS_DEFAULT_E, AMP_BUCKET_DF, AMP_E, AMP_P).weight == AMP_SPILL_WEIGHT,
	    "qos-default-e: default spills up without weight");
}

static void
test_rt(void)
{
	for (uint32_t s = 0; s < 2; s++) {
		for (uint32_t d = 0; d < 2; d++) {
			struct amp_edge sym = amp_rt_edge(AMP_MODE_SYMMETRIC, s, d);
			CHECK(sym.allowed && sym.steal, "symmetric rt %u->%u", s, d);
			for (uint32_t m = AMP_MODE_QOS; m <= AMP_MODE_MAX; m++) {
				struct amp_edge e = amp_rt_edge(m, s, d);
				CHECK(e.allowed == (s == d) && e.steal == (s == d), "%s rt %u->%u: %d", mode_name[m], s, d, e.allowed);
			}
		}
	}
}

static void
test_offer(void)
{
	const uint32_t all = ~0u, two_parked = ~0xC0u, none_big = ~0xF0u;

	/* symmetric: the boot's mask until the governor parks, then the governor's */
	CHECK(amp_offer(AMP_MODE_SYMMETRIC, all, 0xF1) == 0xF1, "symmetric boot 0xf1");
	CHECK(amp_offer(AMP_MODE_SYMMETRIC, all, all) == all, "symmetric boot all");
	CHECK(amp_offer(AMP_MODE_SYMMETRIC, two_parked, 0xF1) == two_parked, "symmetric parked");
	for (uint32_t m = AMP_MODE_QOS; m <= AMP_MODE_MAX; m++) {
		CHECK(amp_offer(m, all, 0xF1) == all, "%s: not every core", mode_name[m]);
		CHECK((amp_offer(m, two_parked, 0xF1) & 0xFFu) == 0x3Fu, "%s: parked M3s offered or A55s missing: %#x",
		    mode_name[m], amp_offer(m, two_parked, 0xF1));
		CHECK((amp_offer(m, none_big, 0xF1) & 0xFFu) == AMP_E_CORES, "%s: all M3s parked: %#x", mode_name[m],
		    amp_offer(m, none_big, 0xF1));
		CHECK((amp_offer(m, none_big & ~0x0Eu, 0xF1) & AMP_E_CORES) == AMP_E_CORES, "%s: an A55 withheld",
		    mode_name[m]);
		for (uint32_t u = 0; u <= 2; u++) {
			CHECK(amp_ui_cpu0(m, u) == 0, "%s: ui_cpu0 %u not stood down", mode_name[m], u);
		}
	}
	for (uint32_t u = 0; u <= 2; u++) {
		CHECK(amp_ui_cpu0(AMP_MODE_SYMMETRIC, u) == u, "symmetric: ui_cpu0 %u changed", u);
		CHECK(amp_ui_cpu0(9, u) == u, "mode 9: ui_cpu0 %u changed", u);
	}
	CHECK(amp_offer(9, all, 0xF1) == 0xF1, "mode 9 not symmetric");
	CHECK(amp_mode_valid(AMP_MODE_MAX) && !amp_mode_valid(AMP_MODE_MAX + 1), "valid modes");
}

int
main(void)
{
	test_homes();
	test_edges();
	test_rt();
	test_offer();
	if (failures != 0) {
		printf("amp-policy: %d failures\n", failures);
		return 1;
	}
	printf("amp-policy: all checks passed\n");
	return 0;
}
