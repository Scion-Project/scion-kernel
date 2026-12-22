/* SPDX-License-Identifier: MIT-0 */
/*
 * Which cluster each kind of work runs on (iOS 27 on the Galaxy S9: the four Cortex-A55s are the efficiency (E) cluster,
 * the four Mongoose M3s the performance (P) cluster), as plain C tested on the host (tools/amp-policy-test.sh). Copied
 * into the fork as osfmk/arm64/hakios.amp_policy.h (profiles/ios-27.copy); osfmk/arm64/starlte_amp.c hands it to XNU's
 * Edge scheduler the way a performance controller would, and the governor (bsd/dev/hakios.exynos_cpufreq.c) asks it
 * which cores to offer.
 *
 * The Edge scheduler keeps a preferred cluster per thread group and scheduling bucket (the QoS bands: fixed priority,
 * foreground, user-initiated, default, utility, background) and an edge per pair of clusters and bucket saying whether a
 * thread may spill from its preferred cluster to the other one (and be stolen by an idle core there), and how much busier
 * its own cluster must be first (the weight). Without a performance controller every bucket prefers the boot cluster,
 * the A55s, and E -> P spill is off: everything would stay on the A55s. These rules replace that.
 *
 * kern.hakios.amp (boot-arg amp=), AMP_MODE_*:
 *   0  symmetric: every bucket prefers the M3s and spills freely both ways, realtime too; the cores offered stay as the
 *      rest of the governor had them (cpu0 and the M3s with sweetspeed&65536, cpu0 dropped by kern.hakios.ui_cpu0)
 *   1  by QoS: fixed priority, foreground, user-initiated and default prefer the M3s and spill to the A55s only when the
 *      M3s are the busier by the weight; utility prefers the A55s and spills up the same way; background never leaves
 *      the A55s; realtime stays on the M3s. All eight cores offered (less M3s the governor parks); ui_cpu0 stands down.
 *   2  as 1, and default QoS prefers the A55s too (spills up by the weight): the M3s for the interface and user-initiated
 *      work only.
 *   3  as 1 for every thread group but the interface's: the focal app's (XNU flags it THREAD_GROUP_FLAGS_UI_APP while
 *      it is focal), SpringBoard's and backboardd's, whose every bucket prefers the M3s whatever its QoS. Their utility
 *      and background threads (layout, image decode, prewarm) then stay with the frames; daemons go to the A55s by QoS.
 *
 * The tuning (kern.hakios.amp_e_from, amp_ui_e_from, amp_spill; struct amp_tune), read at each mode given:
 *   e_from     the first bucket a thread group that is not the interface's runs on the A55s (AMP_BUCKET_DF, UT or BG;
 *              AMP_BUCKETS: none), AMP_TUNE_MODE for the mode's own (UT in 1 and 3, DF in 2)
 *   ui_e_from  the same for the interface's thread groups in mode 3 (AMP_TUNE_MODE: none, every bucket on the M3s)
 *   spill      the weight of a spill from the M3s to the A55s and of an A55 bucket's spill up (AMP_TUNE_MODE: 64)
 *   down       1: a thread that prefers the M3s may spill to the A55s (the modes); 0: never, it waits for an M3 as in
 *              symmetric mode, where the A55s are not offered while the interface is in use. XNU's Edge scheduler sends a
 *              thread whose cluster has no idle core to an idle core of the other at once, whatever the weight, so the
 *              weight alone cannot keep the interface's threads off the A55s. XNU still moves threads off a cluster
 *              that is not recommended (all M3s taken away) whatever the edges.
 * Edges are per bucket, not per thread group: a bucket that prefers the A55s in any group spills up by the weight, and
 * background that does never spills up (as the modes alone). Edge needs a lower QoS never less strict than a higher
 * one; a "from" bucket keeps that, a mask could not.
 *
 * Nothing here talks to hardware, takes a lock or allocates.
 */
#ifndef HAKIOS_AMP_POLICY_H
#define HAKIOS_AMP_POLICY_H

#include <stdbool.h>
#include <stdint.h>

#define AMP_MODE_SYMMETRIC      0u
#define AMP_MODE_QOS            1u
#define AMP_MODE_QOS_DEFAULT_E  2u
#define AMP_MODE_QOS_UI_P       3u
#define AMP_MODE_MAX            AMP_MODE_QOS_UI_P

/* XNU's sched_bucket_t order (osfmk/kern/sched.h) */
#define AMP_BUCKET_FIXPRI       0u
#define AMP_BUCKET_FG           1u
#define AMP_BUCKET_IN           2u
#define AMP_BUCKET_DF           3u
#define AMP_BUCKET_UT           4u
#define AMP_BUCKET_BG           5u
#define AMP_BUCKETS             6u

#define AMP_E                   0u      /* the A55s: logical cpus 0-3 */
#define AMP_P                   1u      /* the M3s: logical cpus 4-7 */
#define AMP_E_CORES             0x0Fu
#define AMP_P_CORES             0xF0u

#define AMP_SPILL_WEIGHT        64u     /* XNU's own default weight for a P -> E spill */
#define AMP_SPILL_MAX           1024u   /* the largest weight the tuning takes */
#define AMP_TUNE_MODE           0xFFFFFFFFu     /* a tuning field left to the mode */

struct amp_tune {
	uint32_t e_from;        /* AMP_BUCKET_DF..AMP_BUCKETS, or AMP_TUNE_MODE */
	uint32_t ui_e_from;     /* the same, for the interface's thread groups in mode 3 */
	uint32_t spill;         /* 0..AMP_SPILL_MAX, or AMP_TUNE_MODE */
	uint32_t down;          /* 0 or 1, or AMP_TUNE_MODE (1) */
};

#define AMP_TUNE_DEFAULT        ((struct amp_tune){ AMP_TUNE_MODE, AMP_TUNE_MODE, AMP_TUNE_MODE, AMP_TUNE_MODE })

struct amp_edge {
	bool allowed;           /* a thread may be placed on the destination cluster */
	bool steal;             /* an idle core of the destination cluster may take it */
	uint32_t weight;        /* how much busier the source must be first (0: any idle core will do) */
};

static inline bool
amp_mode_valid(uint32_t mode)
{
	return mode <= AMP_MODE_MAX;
}

/* the cluster a bucket's threads prefer (a thread group that is not the interface's) */
static inline uint32_t
amp_home(uint32_t mode, uint32_t bucket)
{
	switch (mode) {
	case AMP_MODE_QOS:
	case AMP_MODE_QOS_UI_P:
		return bucket >= AMP_BUCKET_UT ? AMP_E : AMP_P;
	case AMP_MODE_QOS_DEFAULT_E:
		return bucket >= AMP_BUCKET_DF ? AMP_E : AMP_P;
	default:
		return AMP_P;
	}
}

/* the cluster a bucket's threads prefer in a thread group that is (ui) or is not the interface's */
static inline uint32_t
amp_home_tg(uint32_t mode, bool ui, uint32_t bucket)
{
	return mode == AMP_MODE_QOS_UI_P && ui ? AMP_P : amp_home(mode, bucket);
}

/* the edge from cluster src to cluster dst for a bucket */
static inline struct amp_edge
amp_edge(uint32_t mode, uint32_t bucket, uint32_t src, uint32_t dst)
{
	const struct amp_edge free_spill = { true, true, 0 };
	const struct amp_edge weighted = { true, true, AMP_SPILL_WEIGHT };
	const struct amp_edge none = { false, false, 0 };

	if (src == dst || mode == AMP_MODE_SYMMETRIC || !amp_mode_valid(mode)) {
		return free_spill;
	}
	if (src == AMP_P) {
		return weighted;        /* P -> E: every bucket, once the M3s are the busier */
	}
	/* E -> P: background never; the buckets that prefer the A55s by the weight; the rest (whose home is P) freely */
	if (bucket >= AMP_BUCKET_BG) {
		return none;
	}
	return amp_home(mode, bucket) == AMP_E ? weighted : free_spill;
}

/* a tuning field's value is one it takes (a "from" bucket: DF, UT, BG or none; a weight up to AMP_SPILL_MAX) */
static inline bool
amp_tune_from_valid(uint32_t from)
{
	return from == AMP_TUNE_MODE || (from >= AMP_BUCKET_DF && from <= AMP_BUCKETS);
}

static inline bool
amp_tune_spill_valid(uint32_t spill)
{
	return spill == AMP_TUNE_MODE || spill <= AMP_SPILL_MAX;
}

/* the first bucket on the A55s, the tuning's or the mode's (AMP_BUCKETS: none) */
static inline uint32_t
amp_e_from(uint32_t mode, bool ui, const struct amp_tune *t)
{
	uint32_t from;

	if (mode == AMP_MODE_SYMMETRIC || !amp_mode_valid(mode)) {
		return AMP_BUCKETS;
	}
	if (ui && mode == AMP_MODE_QOS_UI_P) {
		from = t->ui_e_from;
		return amp_tune_from_valid(from) && from != AMP_TUNE_MODE ? from : AMP_BUCKETS;
	}
	from = t->e_from;
	if (amp_tune_from_valid(from) && from != AMP_TUNE_MODE) {
		return from;
	}
	return mode == AMP_MODE_QOS_DEFAULT_E ? AMP_BUCKET_DF : AMP_BUCKET_UT;
}

static inline bool
amp_tune_down_valid(uint32_t down)
{
	return down == AMP_TUNE_MODE || down <= 1u;
}

static inline bool
amp_down(const struct amp_tune *t)
{
	return !amp_tune_down_valid(t->down) || t->down != 0u;
}

static inline uint32_t
amp_spill(const struct amp_tune *t)
{
	return amp_tune_spill_valid(t->spill) && t->spill != AMP_TUNE_MODE ? t->spill : AMP_SPILL_WEIGHT;
}

/* amp_home_tg() with the tuning */
static inline uint32_t
amp_home_tuned(uint32_t mode, bool ui, uint32_t bucket, const struct amp_tune *t)
{
	return bucket >= amp_e_from(mode, ui, t) ? AMP_E : AMP_P;
}

/* amp_edge() with the tuning: a bucket on the A55s in any thread group spills up by the weight (background never) */
static inline struct amp_edge
amp_edge_tuned(uint32_t mode, uint32_t bucket, uint32_t src, uint32_t dst, const struct amp_tune *t)
{
	const struct amp_edge free_spill = { true, true, 0 };
	const struct amp_edge weighted = { true, true, amp_spill(t) };
	const struct amp_edge none = { false, false, 0 };
	uint32_t from = amp_e_from(mode, false, t), ui_from = amp_e_from(mode, true, t);

	if (src == dst || mode == AMP_MODE_SYMMETRIC || !amp_mode_valid(mode)) {
		return free_spill;
	}
	if (src == AMP_P) {
		return amp_down(t) ? weighted : none;
	}
	if (bucket < from && bucket < ui_from) {
		return free_spill;      /* no group keeps this bucket on the A55s */
	}
	return bucket >= AMP_BUCKET_BG ? none : weighted;
}

/* the realtime edge from src to dst: symmetric spills both ways, the QoS modes keep realtime on its cluster (XNU's default) */
static inline struct amp_edge
amp_rt_edge(uint32_t mode, uint32_t src, uint32_t dst)
{
	const struct amp_edge free_spill = { true, true, 0 };
	const struct amp_edge none = { false, false, 0 };

	return src == dst || mode == AMP_MODE_SYMMETRIC || !amp_mode_valid(mode) ? free_spill : none;
}

/*
 * The cores to offer before kern.hakios.ui_cpu0 has its say. `parked` is the governor's mask (all, less the M3s it
 * parked), `boot` what the boot offered (0xF1 with sweetspeed&65536, else all). Symmetric: as before (the boot's mask
 * until the governor parks something). The QoS modes: every A55 and the M3s not parked.
 */
static inline uint32_t
amp_offer(uint32_t mode, uint32_t parked, uint32_t boot)
{
	if (mode == AMP_MODE_SYMMETRIC || !amp_mode_valid(mode)) {
		return parked == ~0u ? boot : parked;
	}
	return parked | AMP_E_CORES;
}

/* the kern.hakios.ui_cpu0 mode that applies: the QoS modes keep the A55s for the work they place there (0: offered) */
static inline uint32_t
amp_ui_cpu0(uint32_t mode, uint32_t ui_cpu0)
{
	return mode == AMP_MODE_SYMMETRIC || !amp_mode_valid(mode) ? ui_cpu0 : 0u;
}

#endif /* HAKIOS_AMP_POLICY_H */
