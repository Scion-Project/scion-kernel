/* SPDX-License-Identifier: MIT-0 */
/* Host test of drivers/power/exynos/cpufreq/hakios.amp_policy.h (tools/amp-policy-test.sh). */
#include <stdio.h>
#include <stdlib.h>
#include "../drivers/power/exynos/cpufreq/hakios.amp_policy.h"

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

static bool
edge_eq(struct amp_edge a, struct amp_edge b)
{
	return a.allowed == b.allowed && a.steal == b.steal && a.weight == b.weight;
}

static void
test_tuned(void)
{
	const struct amp_tune def = AMP_TUNE_DEFAULT;
	const uint32_t froms[] = { AMP_BUCKET_DF, AMP_BUCKET_UT, AMP_BUCKET_BG, AMP_BUCKETS, AMP_TUNE_MODE };
	const uint32_t spills[] = { 0, 16, AMP_SPILL_WEIGHT, AMP_SPILL_MAX, AMP_TUNE_MODE };

	/* left to the modes, the tuning is the modes */
	for (uint32_t m = 0; m <= AMP_MODE_MAX + 1; m++) {
		for (uint32_t b = 0; b < AMP_BUCKETS; b++) {
			for (uint32_t ui = 0; ui < 2; ui++) {
				CHECK(amp_home_tuned(m, ui, b, &def) == amp_home_tg(m, ui, b), "mode %u ui %u bucket %u: tuned home", m, ui, b);
			}
			for (uint32_t s = 0; s < 2; s++) {
				for (uint32_t d = 0; d < 2; d++) {
					CHECK(edge_eq(amp_edge_tuned(m, b, s, d, &def), amp_edge(m, b, s, d)), "mode %u bucket %u %u->%u: tuned edge",
					    m, b, s, d);
				}
			}
		}
	}
	/* every tuning: Edge's order, a home's own edge free, background never up, the interface's group only in mode 3 */
	for (uint32_t i = 0; i < 5; i++) {
		for (uint32_t j = 0; j < 5; j++) {
			for (uint32_t k = 0; k < 5; k++) {
				struct amp_tune t = { froms[i], froms[j], spills[k], k % 3 == 0 ? 0u : k % 3 == 1 ? 1u : AMP_TUNE_MODE };
				bool down = t.down != 0u;
				for (uint32_t m = 0; m <= AMP_MODE_MAX; m++) {
					for (uint32_t b = 0; b < AMP_BUCKETS; b++) {
						uint32_t hu = amp_home_tuned(m, true, b, &t), ho = amp_home_tuned(m, false, b, &t);
						if (m != AMP_MODE_QOS_UI_P) {
							CHECK(hu == ho, "mode %u: the interface's group placed apart", m);
						}
						if (b < AMP_BUCKET_DF || m == AMP_MODE_SYMMETRIC) {
							CHECK(hu == AMP_P && ho == AMP_P, "mode %u bucket %u off the M3s", m, b);
						}
						if (b > 0) {
							CHECK(!(amp_home_tuned(m, false, b - 1, &t) == AMP_E && ho == AMP_P), "mode %u: home order", m);
						}
						for (uint32_t s = 0; s < 2; s++) {
							struct amp_edge e = amp_edge_tuned(m, b, s, s ^ 1u, &t);
							if (b > 0) {
								struct amp_edge up = amp_edge_tuned(m, b - 1, s, s ^ 1u, &t);
								CHECK(!(e.allowed && !up.allowed) && !(e.steal && !up.steal), "mode %u bucket %u: Edge order", m, b);
							}
							if (m != AMP_MODE_SYMMETRIC && s == AMP_E && b == AMP_BUCKET_BG && (ho == AMP_E || hu == AMP_E)) {
								CHECK(!e.allowed, "mode %u: background spills up", m);
							}
							/* the edge into a home is open unless it is background (or down 0 and the home the A55s) */
							if ((ho == s || hu == s) && b != AMP_BUCKET_BG && (down || s == AMP_P)) {
								CHECK(amp_edge_tuned(m, b, s ^ 1u, s, &t).allowed, "mode %u bucket %u: no way home", m, b);
							}
							if (m != AMP_MODE_SYMMETRIC && s == AMP_P) {
								CHECK(e.allowed == down && e.steal == down, "mode %u bucket %u: down %u, edge %d", m, b, t.down, e.allowed);
							}
							if (m != AMP_MODE_SYMMETRIC && s == AMP_P && down) {
								CHECK(e.weight == (spills[k] == AMP_TUNE_MODE ? AMP_SPILL_WEIGHT : spills[k]), "mode %u: spill weight %u",
								    m, e.weight);
							}
						}
					}
				}
			}
		}
	}
	/* what each field does */
	struct amp_tune t = { AMP_BUCKET_DF, AMP_TUNE_MODE, AMP_TUNE_MODE, AMP_TUNE_MODE };
	CHECK(amp_home_tuned(AMP_MODE_QOS_UI_P, false, AMP_BUCKET_DF, &t) == AMP_E, "e_from DF: daemon default not on E");
	CHECK(amp_home_tuned(AMP_MODE_QOS_UI_P, true, AMP_BUCKET_DF, &t) == AMP_P, "e_from DF: interface default on E");
	CHECK(amp_home_tuned(AMP_MODE_QOS_UI_P, true, AMP_BUCKET_BG, &t) == AMP_P, "e_from DF: interface background on E");
	t = (struct amp_tune){ AMP_TUNE_MODE, AMP_BUCKET_BG, AMP_TUNE_MODE, AMP_TUNE_MODE };
	CHECK(amp_home_tuned(AMP_MODE_QOS_UI_P, true, AMP_BUCKET_BG, &t) == AMP_E, "ui_e_from BG: interface background on P");
	CHECK(amp_home_tuned(AMP_MODE_QOS_UI_P, true, AMP_BUCKET_UT, &t) == AMP_P, "ui_e_from BG: interface utility on E");
	CHECK(amp_home_tuned(AMP_MODE_QOS, true, AMP_BUCKET_UT, &t) == AMP_E, "ui_e_from in mode 1");
	t = (struct amp_tune){ AMP_BUCKETS, AMP_TUNE_MODE, AMP_TUNE_MODE, AMP_TUNE_MODE };
	CHECK(amp_home_tuned(AMP_MODE_QOS, false, AMP_BUCKET_BG, &t) == AMP_P, "e_from none: background on E");
	CHECK(amp_edge_tuned(AMP_MODE_QOS, AMP_BUCKET_BG, AMP_E, AMP_P, &t).allowed, "e_from none: background held on E");
	/* values the tuning does not take are the mode's */
	t = (struct amp_tune){ AMP_BUCKET_IN, 1, AMP_SPILL_MAX + 1, 2 };
	for (uint32_t m = 0; m <= AMP_MODE_MAX; m++) {
		for (uint32_t b = 0; b < AMP_BUCKETS; b++) {
			CHECK(amp_home_tuned(m, true, b, &t) == amp_home_tg(m, true, b), "mode %u: a bad ui_e_from taken", m);
			CHECK(amp_home_tuned(m, false, b, &t) == amp_home(m, b), "mode %u: a bad e_from taken", m);
			CHECK(edge_eq(amp_edge_tuned(m, b, AMP_P, AMP_E, &t), amp_edge(m, b, AMP_P, AMP_E)), "mode %u: a bad spill taken", m);
		}
	}
	CHECK(!amp_tune_from_valid(AMP_BUCKET_IN) && amp_tune_from_valid(AMP_BUCKETS) && !amp_tune_from_valid(AMP_BUCKETS + 1),
	    "from values");
	CHECK(amp_tune_spill_valid(AMP_SPILL_MAX) && !amp_tune_spill_valid(AMP_SPILL_MAX + 1), "spill values");
	CHECK(amp_tune_down_valid(0) && amp_tune_down_valid(1) && !amp_tune_down_valid(2), "down values");
	/* down 0: every bucket that prefers the M3s stays there, utility still spills up from the A55s */
	t = (struct amp_tune){ AMP_TUNE_MODE, AMP_TUNE_MODE, AMP_TUNE_MODE, 0 };
	for (uint32_t b = 0; b < AMP_BUCKETS; b++) {
		struct amp_edge e = amp_edge_tuned(AMP_MODE_QOS_UI_P, b, AMP_P, AMP_E, &t);
		CHECK(!e.allowed && !e.steal, "down 0: bucket %u spills to the A55s", b);
		CHECK(edge_eq(amp_edge_tuned(AMP_MODE_SYMMETRIC, b, AMP_P, AMP_E, &t), amp_edge(AMP_MODE_SYMMETRIC, b, AMP_P, AMP_E)),
		    "down 0 changed symmetric");
	}
	CHECK(amp_edge_tuned(AMP_MODE_QOS_UI_P, AMP_BUCKET_UT, AMP_E, AMP_P, &t).allowed, "down 0: utility held on the A55s");
}

int
main(void)
{
	test_homes();
	test_edges();
	test_rt();
	test_offer();
	test_tuned();
	if (failures != 0) {
		printf("amp-policy: %d failures\n", failures);
		return 1;
	}
	printf("amp-policy: all checks passed\n");
	return 0;
}
