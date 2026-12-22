/* SPDX-License-Identifier: MIT-0 */
/*
 * The Galaxy S9 panel's state as read back (bsd/dev/hakios.s6e3ha8.c, kern.hakios.panel_state): what the panel holds now,
 * read only (nothing sent but the keys), against what the driver last sent it. Plain C, no kernel: the driver fills a
 * struct ha8_state with the reads and the expectations, tools/s6e3ha8_state_test.c checks the verdict and the line.
 *
 * Why: the panel's registers are past the framebuffer, so a screenshot cannot see them. kern.hakios.panel_readback sends
 * a level first and so can only say the send works; this one says whether what the panel holds now (after any number
 * of lock/wake cycles, display offs and ons, brightness ramps) is still what was sent, and gives a fingerprint of all of
 * it that a test can compare between two moments (the regression gate: after its lock cycles, the same as at start).
 *
 * Registers (lengths: hakios.s6e3ha8_color.h, hakios.s6e3ha8_gamma.h): 0A the power mode (1), CA the gamma (34), B1 the
 * AOR (2), DF the colour block (55), DE (its first 40), DD (19).
 */
#ifndef HAKIOS_S6E3HA8_STATE_H
#define HAKIOS_S6E3HA8_STATE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifndef KERNEL
#include <stdio.h>
#endif

/* tools/s6e3ha8_state_test.c builds broken variants with HA8_STATE_MUTATION=1..4 (each must be caught) */
#ifndef HA8_STATE_MUTATION
#define HA8_STATE_MUTATION 0
#endif

#define HA8_STATE_CA    34
#define HA8_STATE_DF    55
#define HA8_STATE_DE    40
#define HA8_STATE_DD    19

struct ha8_state {
	/* read from the panel (have_* false: the read did not come back) */
	bool have_pm, have_ca, have_b1, have_df, have_de, have_dd;
	uint8_t pm, ca[HA8_STATE_CA], b1[2], df[HA8_STATE_DF], de[HA8_STATE_DE], dd[HA8_STATE_DD];
	/* what the driver last sent: the level (-1 none), the gamma row for it (ca_known false: no gamma sent, the AOR
	 * alone), the AOR, the colour block (df_known false: never sent, left as found) */
	int level;
	bool ca_known, df_known;
	uint8_t ca_sent[HA8_STATE_CA], df_sent[HA8_STATE_DF];
	uint16_t aor_sent;
};

/* FNV-1a, 32 bits */
static inline uint32_t
ha8_state_fnv(uint32_t h, const uint8_t *p, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		h ^= p[i];
		h *= 16777619u;
	}
	return h;
}

/* the first byte where `a' and `b' differ, -1 if none */
static inline int
ha8_state_differs(const uint8_t *a, const uint8_t *b, size_t n)
{
	for (size_t i = 0; i + (HA8_STATE_MUTATION == 1) < n; i++) {
		if (a[i] != b[i]) {
			return (int)i;
		}
	}
	return -1;
}

/* the fingerprint of everything read (a register not read counts as such, not as zeros) */
static inline uint32_t
ha8_state_hash(const struct ha8_state *s)
{
	uint32_t h = 2166136261u;
	const uint8_t have[6] = { s->have_pm, s->have_ca, s->have_b1, s->have_df, s->have_de, s->have_dd };

	h = ha8_state_fnv(h, have, sizeof(have));
	h = s->have_pm ? ha8_state_fnv(h, &s->pm, 1) : h;
	h = s->have_ca ? ha8_state_fnv(h, s->ca, HA8_STATE_CA) : h;
	h = s->have_b1 ? ha8_state_fnv(h, s->b1, 2) : h;
	h = s->have_df ? ha8_state_fnv(h, s->df, HA8_STATE_DF) : h;
	h = s->have_de && HA8_STATE_MUTATION != 2 ? ha8_state_fnv(h, s->de, HA8_STATE_DE) : h;
	h = s->have_dd ? ha8_state_fnv(h, s->dd, HA8_STATE_DD) : h;
	return h;
}

/* true when every register was read and what was sent is what the panel holds (CA, B1, DF; DE/DD are not sent) */
static inline bool
ha8_state_as_sent(const struct ha8_state *s)
{
	bool all = HA8_STATE_MUTATION == 4 || (s->have_pm && s->have_ca && s->have_b1 && s->have_df && s->have_de && s->have_dd);
	bool ca = !s->ca_known || ha8_state_differs(s->ca, s->ca_sent, HA8_STATE_CA) < 0;
	bool b1 = s->level < 0 || ((uint16_t)(s->b1[0] << 8 | s->b1[1]) == s->aor_sent);
	bool df = !s->df_known || HA8_STATE_MUTATION == 3 || ha8_state_differs(s->df, s->df_sent, HA8_STATE_DF) < 0;

	return all && ca && b1 && df;
}

/*
 * One line: "level L 0A pm CA ok|DIFF@i rd/sent|- B1 rrrr ok|DIFF(sent ssss) DF ok|DIFF@i|found DE dddddddd DD dddddddd
 * hash hhhhhhhh AS-SENT|NOT-AS-SENT". The hash covers the bytes read; two lines taken at the same level compare whole.
 * Returns the length written (snprintf's, may be cut).
 */
static inline int
ha8_state_line(const struct ha8_state *s, char *out, size_t n)
{
	int ca_at = s->have_ca && s->ca_known ? ha8_state_differs(s->ca, s->ca_sent, HA8_STATE_CA) : -1;
	int df_at = s->have_df && s->df_known ? ha8_state_differs(s->df, s->df_sent, HA8_STATE_DF) : -1;
	uint16_t b1 = (uint16_t)(s->b1[0] << 8 | s->b1[1]);
	char ca[32], b1s[40], df[32];

	if (!s->have_ca) {
		snprintf(ca, sizeof(ca), "NOT-READ");
	} else if (!s->ca_known) {
		snprintf(ca, sizeof(ca), "%08x", ha8_state_fnv(2166136261u, s->ca, HA8_STATE_CA));
	} else if (ca_at < 0) {
		snprintf(ca, sizeof(ca), "ok");
	} else {
		snprintf(ca, sizeof(ca), "DIFF@%d %02X/%02X", ca_at, s->ca[ca_at], s->ca_sent[ca_at]);
	}
	if (!s->have_b1) {
		snprintf(b1s, sizeof(b1s), "NOT-READ");
	} else if (s->level < 0 || b1 == s->aor_sent) {
		snprintf(b1s, sizeof(b1s), "%04x ok", b1);
	} else {
		snprintf(b1s, sizeof(b1s), "%04x DIFF(sent %04x)", b1, s->aor_sent);
	}
	if (!s->have_df) {
		snprintf(df, sizeof(df), "NOT-READ");
	} else if (!s->df_known) {
		snprintf(df, sizeof(df), "found %08x", ha8_state_fnv(2166136261u, s->df, HA8_STATE_DF));
	} else if (df_at < 0) {
		snprintf(df, sizeof(df), "ok");
	} else {
		snprintf(df, sizeof(df), "DIFF@%d %02X/%02X", df_at, s->df[df_at], s->df_sent[df_at]);
	}
	return snprintf(out, n, "level %d 0A %02x CA %s B1 %s DF %s DE %08x DD %08x hash %08x %s", s->level,
	    s->have_pm ? s->pm : 0xff, ca, b1s, df,
	    s->have_de ? ha8_state_fnv(2166136261u, s->de, HA8_STATE_DE) : 0,
	    s->have_dd ? ha8_state_fnv(2166136261u, s->dd, HA8_STATE_DD) : 0,
	    ha8_state_hash(s), ha8_state_as_sent(s) ? "AS-SENT" : "NOT-AS-SENT");
}

#endif /* HAKIOS_S6E3HA8_STATE_H */
