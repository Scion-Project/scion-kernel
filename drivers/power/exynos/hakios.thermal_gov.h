/* SPDX-License-Identifier: MIT-0 */
/*
 * The Galaxy S9's thermal governor: the state machine that turns the TMU's readings (and the battery's, when the charger
 * driver reads its thermistor) into a level, and each level into caps on the M3s', the A55s' and the GPU's clocks.
 * Plain C, no kernel: the iOS 27 kernel's TMU driver runs it on every reading (the fork's bsd/dev/hakios.exynos_tmu.c, which
 * gets this file as bsd/sys/hakios.thermal_gov.h through profiles/ios-27.copy), its CPU governor and GPU driver apply the
 * caps, and tools/thermal-gov-test.sh checks the same code on the host. docs/ios27/THERMAL.md has the whole of it.
 *
 * Why. What the kernel had: the CPU governor's own cooling (one level off a cluster's ceiling a second from 83 C on the big
 * zone, 76 C on the little one, back 5 C under; the lowest level at 96 C), the GPU's clock at 455 MHz from 85 C on its own
 * sensor and 260 MHz from 95, and the run ended at 110 C. That is Samsung's control point copied, without Samsung's power
 * allocator in front of it, which already takes power away from 55 C (the BIG zone's switch-on trip) so that 83 is a target
 * it rarely passes. On phone 1 (9 Dec) the M3s ran at 1794 MHz most of a first-boot burst at 82-86 C and peaked at 85.9 C.
 * This adds steps under that, from 70 C, on the hottest zone.
 *
 * The levels (the defaults; thermgov_trips= moves the five SoC trips, thermgov_batt= the four battery ones):
 *   level  SoC (hottest zone)  battery    M3s at most   A55s at most   GPU at most   M3s parked (thermgov_park=, off)
 *     0    under 78 C          under 44   (as before)   (as before)    (as before)   -
 *     1    78 C                44.0 C     1586 MHz      -              -             -
 *     2    83 C                46.0 C     1261 MHz      1690 MHz       -             -
 *     3    88 C                48.0 C     962 MHz       1456 MHz       455 MHz       -
 *     4    92 C                50.0 C     650 MHz       1248 MHz       455 MHz       -
 *     5    95 C                (never)    650 MHz       1053 MHz       260 MHz       two (park=1) or four (park=2)
 * These trips are the 20 Dec ones. The 10 Dec ones (70,75,80,85,95 and 40,42,44,46: TGOV_CFG_TUNED_1210) held the M3s at
 * 962-1586 MHz for whole boots on phone 1 (20 Dec, 19:32Z): the phone sits on a charging port, its battery read 40.9 C two
 * seconds after the start (level 1, 1586 MHz, with the SoC at 52 C), one SoC reading of 75.4 C gave level 2 (1261 MHz), which
 * the battery at 41.6-42.7 C then held with the SoC at 58-71 C, and at 44.0 C the battery gave level 3 (962 MHz, the GPU at
 * 455 MHz) with the SoC at 70.9 C: four M3s at 100% for ten minutes at half of Samsung's rate, 12-25 C under Samsung's
 * control point. Samsung's kernel has no battery trip on the CPU at all: 41/42/46 C are its charging bands (the charger
 * driver here stops charging at 41.0 C by itself), and the battery counts as overheated from 50.0 C (temp_high_threshold,
 * back at 45.0). So now: the SoC trips are Samsung's own points (78 C the G3D's switch-on, 83 C BIG's control point, 88 C
 * the G3D's control point, 92 C between BIG's hotplug-in 91 and hotplug-out 96, 95 C as before), and the battery's are
 * 44.0 C (chg_high_temp's recovery), 46.0 C (chg_high_temp), 48.0 C and 50.0 C (temp_high_threshold). The CPU governor's
 * own cooling from 83 C, the 96 C cut and the 110 C stop are as they were. NOT run on a phone when written.
 * A level is entered at once, on the raw reading that reaches its trip (several levels at once if need be). It is left one
 * level at a time, and only when all three hold:
 *   - it has been held thermgov_hold readings (30, a reading a second) since it was entered or last changed;
 *   - for thermgov_dwell readings in a row (10) the release value was under the trip less the hysteresis (8 C for the SoC;
 *     2 C for the battery, as Samsung's battery bands);
 *   - the release value is the higher of the raw reading and an average of the readings (each new one weighs 1/2^
 *     thermgov_filter, 1/4: about 4 s), so a dip of a second or two between bursts does not count as cooling.
 * Why (phone 1, 9 Dec, T1 with thermgov=1 and the first parameters, 5 C and 5 readings, no average, no hold): the BIG zone
 * under a UI load swings 55-73 C within 10-30 s, so level 1 was entered at 70-73 C and left 6-26 s later at 57-63 C, 20
 * level lines in 23 minutes. Replayed through this rule (tools/thermal_gov_test.c, tools/thermal-traces/), the same readings
 * give 4 changes instead of 28, and the level is at every reading at least what the first rule gave, so the caps came no
 * later and left no sooner: the peak cannot have been raised by the change (the cost: level 1 held 650 s instead of 427 s).
 * The entry is never filtered: a level comes on the first reading over its trip, as before.
 * The caps only ever lower: every other ceiling (the governor's 83 C cooling, the 96 C cut, the 1794 MHz rule, the GPU's own
 * 85/95 C) still holds, and the end of the run at 110 C is unchanged.
 *
 * Failing safe. A SoC reading is not used when it is missing (the TMU read nothing), outside -20 to 125 C (the BSP clamps
 * every reading to 10-125), or more than 25 C away from the last one used per reading since (a 25 C jump in one second is
 * more than the fastest rise seen, two M3s at 2314 MHz: 46 to 92 C in a few seconds; a real change still gets through after
 * a reading or two, as the allowance grows with each reading missed). After thermgov_failsafe_reads (3) readings in a row
 * with nothing used -- and when the TMU driver stops calling at all (tgov_effective(): no step for 5 s) -- the level is at
 * least thermgov_failsafe (3), never nothing: without a temperature the 110 C stop cannot see the heat either. A missing or
 * odd battery reading only leaves the battery out (it is not read at all unless the charger driver runs: sweetchg=1 or 2).
 *
 * Facts (read, not copied) from Samsung's kernel for the S9, Scion-Project/android_kernel_samsung_exynos9810 lineage-24.0,
 * arch/arm64/boot/dts/exynos/exynos9810-starlte_eur_open_26.dts: thermal-zones BIG (big-switch-on 55 C hysteresis 2, big-
 * control-temp 83, alerts 95/100/105/110, hot 115; hysteresis 5), LITTLE (alerts 76, 81, 86, 91, 96, 101; hot 115), G3D
 * (switch-on 78, control 88), BIG@10070000 hotplug_out_threshold 96 / hotplug_in_threshold 91; the cpufreq domains' levels
 * (cpucl1 min-freq 650000, cpucl0 455000); the GPU's gpu_dvfs_table (572/546/455/338/299/260 MHz) and gpu_temp_throttling
 * (572, 546, 455, 338, 260, 260); the battery node: swelling_high_temp_block 41.0 / recovery 39.0, mix_high_temp 42.0 /
 * 39.0, chg_high_temp 46.0 / 44.0, temp_high_threshold 50.0 / 45.0, temp_highlimit 80.0. Every number in the table above
 * is a level of those tables; the trips themselves are this file's, under Samsung's (whose power allocator is not here).
 *
 * The first parameters ran on phone 1 (9 Dec, T1 and T2); these tuned ones have NOT run on a phone.
 */
#ifndef HAKIOS_THERMAL_GOV_H
#define HAKIOS_THERMAL_GOV_H

#include <stdbool.h>
#include <stdint.h>

#define TGOV_LEVELS             6               /* 0 (none) to 5 */
#define TGOV_TOP                (TGOV_LEVELS - 1)
#define TGOV_NOT_READ_MC        (-273000)
#define TGOV_NOT_READ_DC        (-2730)
#define TGOV_SOC_MIN_MC         (-20000)        /* a SoC reading outside these is not believed */
#define TGOV_SOC_MAX_MC         125000          /* (tmu.h EXYNOS_MAX_TEMP: the BSP's clamp) */
#define TGOV_JUMP_MC            25000           /* the most a SoC reading may move from the last one used, per reading */
#define TGOV_BATT_MIN_DC        (-200)          /* a battery reading outside these is not believed (tenths of a degree) */
#define TGOV_BATT_MAX_DC        900             /* (the thermistor table's top, 90.0 C) */
#define TGOV_STALE_MS           5000            /* no step for this long: the TMU driver has stopped calling */

enum tgov_cause { TGOV_NONE, TGOV_SOC, TGOV_BATTERY, TGOV_FAILSAFE };

struct tgov_cfg {
	int32_t soc_mc[TGOV_LEVELS];    /* [k]: the hottest zone's trip into level k (k 1-5; [0] unused) */
	int32_t batt_dc[TGOV_LEVELS];   /* [k]: the battery's, tenths of a degree (0: none; [5] always 0) */
	int32_t soc_hyst_mc;
	int32_t batt_hyst_dc;
	uint32_t dwell;                 /* readings in a row under the release point before one level down */
	uint32_t hold;                  /* readings a level is kept at least, from its entry or last change (0: none) */
	uint32_t filter;                /* the release average: each reading weighs 1/2^filter (0: no average, the raw reading) */
	uint32_t fail_reads;            /* readings in a row with no SoC temperature used before the fail-safe level */
	uint32_t failsafe;              /* that level (1-5) */
};

#define TGOV_CFG_DEFAULT { \
	.soc_mc = { 0, 78000, 83000, 88000, 92000, 95000 }, \
	.batt_dc = { 0, 440, 460, 480, 500, 0 }, \
	.soc_hyst_mc = 8000, .batt_hyst_dc = 20, .dwell = 10, .hold = 30, .filter = 2, .fail_reads = 3, .failsafe = 3 }

/* the 10 Dec trips with the tuned release (the default until 20 Dec; see the head: they held the M3s at half rate) */
#define TGOV_CFG_TUNED_1210 { \
	.soc_mc = { 0, 70000, 75000, 80000, 85000, 95000 }, \
	.batt_dc = { 0, 400, 420, 440, 460, 0 }, \
	.soc_hyst_mc = 8000, .batt_hyst_dc = 20, .dwell = 10, .hold = 30, .filter = 2, .fail_reads = 3, .failsafe = 3 }

/* the first parameters (9 Dec, run on phone 1 as T1/T2): 5 C, 5 readings, no hold, no average; they oscillated */
#define TGOV_CFG_FIRST { \
	.soc_mc = { 0, 70000, 75000, 80000, 85000, 95000 }, \
	.batt_dc = { 0, 400, 420, 440, 460, 0 }, \
	.soc_hyst_mc = 5000, .batt_hyst_dc = 20, .dwell = 5, .hold = 0, .filter = 0, .fail_reads = 3, .failsafe = 3 }

/* what a level allows: 0 is "no cap from here" */
struct tgov_caps {
	uint32_t big_khz, lit_khz, gpu_khz;
	uint32_t m3_park;               /* 1: park M3s if thermgov_park= allows it */
};

static const struct tgov_caps tgov_caps_of[TGOV_LEVELS] = {
	{ 0, 0, 0, 0 },
	{ 1586000, 0, 0, 0 },
	{ 1261000, 1690000, 0, 0 },
	{ 962000, 1456000, 455000, 0 },
	{ 650000, 1248000, 455000, 0 },
	{ 650000, 1053000, 260000, 1 },
};

struct tgov_in {
	int32_t soc_mc;                 /* the hottest zone, or TGOV_NOT_READ_MC */
	int32_t batt_dc;                /* the battery, or TGOV_NOT_READ_DC */
};

struct tgov {
	uint32_t level;
	enum tgov_cause cause;          /* what holds the level now */
	uint32_t below;                 /* readings in a row that allow one level down */
	uint32_t since;                 /* readings since the level last changed */
	int32_t avg_mc;                 /* the release average of the SoC readings used (TGOV_NOT_READ_MC: none yet) */
	uint32_t missed;                /* readings in a row with no SoC temperature used */
	bool seen;                      /* a SoC reading was ever used */
	int32_t last_mc;                /* the last SoC reading used */
	int32_t batt_dc;                /* the last battery reading used (TGOV_NOT_READ_DC: none this time) */
	uint32_t rejected;              /* SoC readings not believed, all told */
	uint32_t changes;
};

#define TGOV_INIT { .level = 0, .cause = TGOV_NONE, .last_mc = TGOV_NOT_READ_MC, .avg_mc = TGOV_NOT_READ_MC, \
	                  .batt_dc = TGOV_NOT_READ_DC }

/* the highest level whose trip t reaches (trips of 0 are none); trips are in ascending order */
static inline uint32_t
tgov_level_at(const int32_t *trip, int32_t t, int32_t less)
{
	uint32_t level = 0;

	for (uint32_t k = 1; k < TGOV_LEVELS; k++) {
		if (trip[k] != 0 && t >= trip[k] - less) {
			level = k;
		}
	}
	return level;
}

/* a configuration holds together: trips ascending, inside their ranges, the fail-safe a real level */
static inline bool
tgov_cfg_ok(const struct tgov_cfg *cfg)
{
	int32_t last = 0;

	for (uint32_t k = 1; k < TGOV_LEVELS; k++) {
		if (cfg->soc_mc[k] < 50000 || cfg->soc_mc[k] > 105000 || cfg->soc_mc[k] <= last) {
			return false;
		}
		last = cfg->soc_mc[k];
	}
	last = 0;
	for (uint32_t k = 1; k < TGOV_LEVELS; k++) {
		if (cfg->batt_dc[k] == 0) {
			continue;
		}
		if (k == TGOV_TOP || cfg->batt_dc[k] < 300 || cfg->batt_dc[k] > 600 || cfg->batt_dc[k] <= last) {
			return false;
		}
		last = cfg->batt_dc[k];
	}
	return cfg->soc_hyst_mc >= 1000 && cfg->soc_hyst_mc <= 10000 && cfg->batt_hyst_dc >= 5 && cfg->batt_hyst_dc <= 50 &&
	       cfg->dwell >= 1 && cfg->dwell <= 60 && cfg->hold <= 600 && cfg->filter <= 4 && cfg->fail_reads >= 1 && cfg->fail_reads <= 30 && cfg->failsafe >= 1 &&
	       cfg->failsafe <= TGOV_TOP;
}

/*
 * One reading. Returns true when the level changed (the caller says so in the log: one line a change). The level never
 * falls more than one step a call, and only after cfg->dwell calls in a row that allow it.
 */
static inline bool
tgov_step(struct tgov *g, const struct tgov_cfg *cfg, struct tgov_in in)
{
	uint32_t before = g->level, want_soc = 0, want_batt = 0, hold_soc, hold_batt = 0, hold, failing_level, want;
	bool soc_ok = in.soc_mc != TGOV_NOT_READ_MC && in.soc_mc >= TGOV_SOC_MIN_MC && in.soc_mc <= TGOV_SOC_MAX_MC;
	bool batt_ok = in.batt_dc != TGOV_NOT_READ_DC && in.batt_dc >= TGOV_BATT_MIN_DC && in.batt_dc <= TGOV_BATT_MAX_DC;

	if (soc_ok && g->seen) {
		int64_t d = (int64_t)in.soc_mc - g->last_mc, allow = (int64_t)TGOV_JUMP_MC * ((int64_t)g->missed + 1);

		soc_ok = d <= allow && -d <= allow;
	}
	if (!soc_ok && in.soc_mc != TGOV_NOT_READ_MC) {
		g->rejected++;
	}
	if (soc_ok) {
		int32_t release_mc;

		g->seen = true;
		g->last_mc = in.soc_mc;
		g->missed = 0;
		if (g->avg_mc == TGOV_NOT_READ_MC || cfg->filter == 0) {
			g->avg_mc = in.soc_mc;
		} else {
			/* the average moves 1/2^filter of the way to the reading (rounding towards zero) */
			g->avg_mc += (int32_t)(((int64_t)in.soc_mc - g->avg_mc) / ((int64_t)1 << cfg->filter));
		}
		release_mc = in.soc_mc > g->avg_mc ? in.soc_mc : g->avg_mc;
		want_soc = tgov_level_at(cfg->soc_mc, in.soc_mc, 0);
		hold_soc = tgov_level_at(cfg->soc_mc, release_mc, cfg->soc_hyst_mc);
	} else {
		g->missed = g->missed < UINT32_MAX ? g->missed + 1 : g->missed;
		hold_soc = g->level;    /* a reading or two missing never lets the level fall */
	}
	g->batt_dc = batt_ok ? in.batt_dc : TGOV_NOT_READ_DC;
	if (batt_ok) {
		want_batt = tgov_level_at(cfg->batt_dc, in.batt_dc, 0);
		hold_batt = tgov_level_at(cfg->batt_dc, in.batt_dc, cfg->batt_hyst_dc);
	}
	failing_level = g->missed >= cfg->fail_reads ? cfg->failsafe : 0;
	if (failing_level != 0) {
		hold_soc = hold_soc > failing_level ? hold_soc : failing_level;
	}
	want = want_soc > want_batt ? want_soc : want_batt;
	want = want > failing_level ? want : failing_level;
	hold = hold_soc > hold_batt ? hold_soc : hold_batt;
	g->since = g->since < UINT32_MAX ? g->since + 1 : g->since;
	if (want > g->level) {
		g->level = want;
		g->below = 0;
	} else if (hold < g->level && g->since > cfg->hold) {
		if (++g->below >= cfg->dwell) {
			g->level--;
			g->below = 0;
		}
	} else {
		g->below = 0;
	}
	/* what holds it: the fail-safe when nothing read is as high, else the higher of SoC and battery (a SoC reading or two
	 * missing keeps the cause it had) */
	if (g->level == 0) {
		g->cause = TGOV_NONE;
	} else if (failing_level != 0 && failing_level >= hold_batt) {
		g->cause = TGOV_FAILSAFE;
	} else if (soc_ok) {
		g->cause = hold_batt > hold_soc ? TGOV_BATTERY : TGOV_SOC;
	} else if (g->cause == TGOV_NONE || g->cause == TGOV_FAILSAFE) {
		g->cause = hold_batt >= g->level ? TGOV_BATTERY : TGOV_SOC;
	}
	if (g->level != before) {
		g->since = 0;
		g->changes++;
		return true;
	}
	return false;
}

/*
 * The level the caps come from: the governor's, or at least the fail-safe when it has not been stepped for TGOV_STALE_MS
 * (the TMU driver stopped, or never started reading after it was asked to). Off: 0.
 */
static inline uint32_t
tgov_effective(bool on, uint32_t level, uint64_t age_ms, const struct tgov_cfg *cfg)
{
	if (!on) {
		return 0;
	}
	if (age_ms > TGOV_STALE_MS && level < cfg->failsafe) {
		return cfg->failsafe;
	}
	return level > TGOV_TOP ? TGOV_TOP : level;
}

/*
 * A boot-argument list of trips, "70,75,80,85,95" (whole degrees; tenths with one decimal, "40.5"): exactly n values into
 * out[1..n], in milli- (scale 1000) or deci-degrees (scale 10). Nothing is written unless the whole list reads; "0" alone is
 * "none" (all zero) when allow_none.
 */
static inline bool
tgov_parse_trips(const char *s, int32_t *out, uint32_t n, int32_t scale, bool allow_none)
{
	int32_t v[TGOV_LEVELS] = { 0 };
	uint32_t k = 0;

	if (s == 0 || n == 0 || n >= TGOV_LEVELS) {
		return false;
	}
	if (allow_none && s[0] == '0' && s[1] == 0) {
		for (k = 1; k <= n; k++) {
			out[k] = 0;
		}
		return true;
	}
	while (*s != 0) {
		int32_t whole = 0, tenth = 0;
		uint32_t digits = 0;

		if (k == n) {
			return false;
		}
		while (*s >= '0' && *s <= '9' && digits < 4) {
			whole = whole * 10 + (*s++ - '0');
			digits++;
		}
		if (digits == 0 || (*s >= '0' && *s <= '9')) {
			return false;
		}
		if (*s == '.') {
			s++;
			if (*s < '0' || *s > '9') {
				return false;
			}
			tenth = *s++ - '0';
		}
		if (*s == ',') {
			s++;
			if (*s == 0) {
				return false;
			}
		} else if (*s != 0) {
			return false;
		}
		v[++k] = whole * scale + tenth * (scale / 10);
	}
	if (k != n) {
		return false;
	}
	for (k = 1; k <= n; k++) {
		out[k] = v[k];
	}
	return true;
}

static inline const char *
tgov_cause_name(enum tgov_cause c)
{
	return c == TGOV_SOC ? "SoC" : c == TGOV_BATTERY ? "battery" : c == TGOV_FAILSAFE ? "fail-safe (no SoC temperature)" : "none";
}

#endif /* HAKIOS_THERMAL_GOV_H */
