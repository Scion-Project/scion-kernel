/* SPDX-License-Identifier: MIT-0 */
/*
 * tools/cs40l27_test.c: drivers/haptic/cs40l27/hakios.cs40l27.h on a computer, under the address and undefined-behaviour
 * sanitizers (tools/cs40l27-test.sh), against a model of the chip behind an I2C bus. The model's register numbers and
 * limits are written out here by hand, not taken from the header, so that a wrong one in the header is seen.
 *
 * The model does what the real chip is known to do that a driver can get wrong: it does not answer while it hibernates and
 * wakes from the message it did not answer; it forgets every register when it hibernates; it takes a while to stay awake;
 * it takes a command some reads after it was sent; it keeps a fault until a 1 is written to it. It writes down as a sin:
 * any write but the ones listed by hand below, a wave started with the PLL closed, with the trigger pin's waves in place,
 * with the output not floating when off, with the boost's ceiling off, above 8 V or changed since the wave before began,
 * or with more than 1.5 A in the coil.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hakios.cs40l27.h"

static unsigned long checks, failures;

#define CHECK(cond, ...) do { checks++; if (!(cond)) { if (failures++ < 40) { printf("FAIL %s:%d: ", __FILE__, __LINE__); \
	printf(__VA_ARGS__); printf("\n"); } } } while (0)

/* ---- the model -------------------------------------------------------------------------------------------------- */

enum { DEVID, REVID, REFCLK, VBST1, VBST2, IPK, DCM, DAC, EINT, MBOX, STATE, LOCK, PROGRAM, PRESS, RELEASE, NREGS };
static const uint32_t b2_map[NREGS] = {
	0x0, 0x4, 0x2C04, 0x3800, 0x3804, 0x3808, 0x381C, 0x7404, 0x10010, 0x13020,
	0x02801F98, 0x02801FA8, 0x02806AF8, 0x02806FB0, 0x02806FB4,
};
static const uint32_t b1_map[NREGS] = {
	0x0, 0x4, 0x2C04, 0x3800, 0x3804, 0x3808, 0x381C, 0x7404, 0x10010, 0x13020,
	0x02800370, 0x02800380, 0x02800FA8, 0x02806FC4, 0x02806FC8,
};
static const uint32_t defaults[NREGS] = {
	[DEVID] = 0x0040A270, [REVID] = 0xB2, [REFCLK] = 0x10, [VBST1] = 0xAA, [VBST2] = 0x1, [IPK] = 0x4A, [DCM] = 0x51,
	[DAC] = 0x01330000, [EINT] = 0x008E8000, [STATE] = 2, [PROGRAM] = 2, [PRESS] = 1, [RELEASE] = 2,
};

struct model {
	const uint32_t *map;
	uint32_t r[NREGS];
	bool hibernating, playing;
	unsigned deaf;                  /* messages not answered before a hibernating chip wakes */
	unsigned nap;                   /* ... that many are missed each time */
	unsigned slow, slow_left;       /* STAY commands before the lock is in force */
	bool goes_active;               /* it answers STAY by going active, not by the lock */
	unsigned lag, lag_left;         /* reads of the mailbox before a command is taken */
	uint32_t returns;               /* faults that come back as soon as they are cleared */
	int stuck;                      /* a register that keeps what it has, or -1 */
	int fail_from, fail_count;      /* messages from this one on are not answered (-1 never), this many */
	int messages;
	unsigned waves, stops, sleeps, sins;
	uint32_t last_wave, wave_vbst;
	uint32_t slept_ms;
};

static void
wrong(struct model *m, const char *what, uint32_t reg, uint32_t value)
{
	if (m->sins++ == 0) {
		printf("  the model: %s (%x := %x)\n", what, reg, value);
	}
}

static void
forget(struct model *m)
{
	uint32_t dev = m->r[DEVID], rev = m->r[REVID], program = m->r[PROGRAM];
	memcpy(m->r, defaults, sizeof(m->r));
	m->r[DEVID] = dev;
	m->r[REVID] = rev;
	m->r[PROGRAM] = program;
	m->slow_left = m->slow;
}

static void
command(struct model *m, uint32_t v)
{
	if (v == 0x02000003) {
		if (m->slow_left > 0) {
			m->slow_left--;
		} else if (m->goes_active) {
			m->r[STATE] = 3;
		} else {
			m->r[LOCK] = 2;
		}
	} else if (v == 0x02000004) {
		if (m->playing) {
			wrong(m, "sent to sleep while a wave plays", 0x13020, v);
		}
		m->sleeps++;
		m->hibernating = true;
		m->deaf = m->nap;
		return;
	} else if (v == 0x05000000) {
		m->stops++;
		m->playing = false;
	} else if (v >= 0x01800000 && v <= 0x01800026) {
		if ((m->r[REFCLK] & 0x800) == 0) {
			wrong(m, "a wave with the PLL closed", 0x13020, v);
		}
		if (m->r[PRESS] != 0x1FF || m->r[RELEASE] != 0x1FF) {
			wrong(m, "a wave with the pin's waves in place", 0x13020, v);
		}
		if ((m->r[DAC] & 0x10000000) == 0) {
			wrong(m, "a wave with the output not floating when off", 0x13020, v);
		}
		if ((m->r[VBST2] & 4) == 0 || m->r[VBST1] < 40 || m->r[VBST1] > 110) {
			wrong(m, "a wave with the boost not held", 0x13020, m->r[VBST1]);
		}
		if (m->r[IPK] > 14 || (m->r[DCM] & 1) != 0) {
			wrong(m, "a wave with the coil not held", 0x13020, m->r[IPK]);
		}
		if (m->r[LOCK] != 2 && m->r[STATE] != 3) {
			wrong(m, "a wave with the chip free to hibernate", 0x13020, v);
		}
		if (m->playing) {
			wrong(m, "a wave on top of another", 0x13020, v);
		}
		m->waves++;
		m->playing = true;
		m->last_wave = v - 0x01800000;
		m->wave_vbst = m->r[VBST1];
	} else {
		wrong(m, "a command never to be sent", 0x13020, v);
	}
	m->r[MBOX] = v;
	m->lag_left = m->lag;
}

static void
written(struct model *m, uint32_t reg, uint32_t v)
{
	int i = 0;
	bool fine;

	while (i < NREGS && m->map[i] != reg) {
		i++;
	}
	switch (i) {
	case MBOX:      command(m, v); return;
	case REFCLK:    fine = (v ^ m->r[i]) == 0 || (v ^ m->r[i]) == 0x800; break;
	case VBST1:     fine = v >= 40 && v <= 110 && !m->playing; break;
	case VBST2:     fine = v == (m->r[i] | 4); break;
	case IPK:       fine = v == 14; break;
	case DCM:       fine = v == (m->r[i] & ~1u); break;
	case DAC:       fine = v == (m->r[i] | 0x10000000); break;
	case EINT:      fine = v == 0x1C700000; break;
	case PRESS:
	case RELEASE:   fine = v == 0x1FF; break;
	default:        fine = false;
	}
	if (!fine) {
		wrong(m, "a write never to be made", reg, v);
	}
	if (i < NREGS && i != m->stuck) {
		m->r[i] = i == EINT ? (m->r[i] & ~v) | m->returns : v;
	}
}

static const char *
transfer(void *ctx, const uint8_t *tx, size_t ntx, uint8_t *rx, size_t nrx)
{
	struct model *m = ctx;
	uint32_t reg = (uint32_t)tx[0] << 24 | (uint32_t)tx[1] << 16 | (uint32_t)tx[2] << 8 | tx[3], v;
	int at = m->messages++;

	if (m->fail_from >= 0 && at >= m->fail_from && at < m->fail_from + m->fail_count) {
		return "the test's bus error";
	}
	if (m->hibernating) {
		if (m->deaf > 0) {
			m->deaf--;
			return "no answer";
		}
		m->hibernating = false;
		forget(m);
	}
	if (ntx == 8 && nrx == 0) {
		written(m, reg, (uint32_t)tx[4] << 24 | (uint32_t)tx[5] << 16 | (uint32_t)tx[6] << 8 | tx[7]);
		return NULL;
	}
	if (ntx != 4 || nrx != 4) {
		wrong(m, "a message of a wrong length", reg, (uint32_t)(ntx * 256 + nrx));
		return NULL;
	}
	v = 0xDEADBEEF;
	for (int i = 0; i < NREGS; i++) {
		if (m->map[i] == reg) {
			v = m->r[i];
			if (i == MBOX && m->lag_left-- == 0) {
				v = m->r[i] = 0;
			}
			reg = 0xFFFFFFFF;
		}
	}
	if (reg != 0xFFFFFFFF) {
		wrong(m, "a read of a register not known", reg, 0);
	}
	rx[0] = (uint8_t)(v >> 24);
	rx[1] = (uint8_t)(v >> 16);
	rx[2] = (uint8_t)(v >> 8);
	rx[3] = (uint8_t)v;
	return NULL;
}

static void
sleep_ms(void *ctx, uint32_t ms)
{
	((struct model *)ctx)->slept_ms += ms;
}

static void
fresh(struct model *m, struct cs40l27 *c)
{
	memset(m, 0, sizeof(*m));
	m->map = b2_map;
	m->fail_from = m->stuck = -1;
	memcpy(m->r, defaults, sizeof(m->r));
	m->nap = 1;
	memset(c, 0xA5, sizeof(*c));
	c->transfer = transfer;
	c->sleep_ms = sleep_ms;
	c->ctx = m;
	c->awake = c->playing = false;
	c->faults = 0;
}

/* identified and awake */
static void
ready(struct model *m, struct cs40l27 *c)
{
	const char *why;
	fresh(m, c);
	why = cs40l27_identify(c);
	CHECK(why == NULL, "identify: %s", why);
	why = cs40l27_wake(c);
	CHECK(why == NULL && c->awake, "wake: %s", why);
}

/* ---- the tests -------------------------------------------------------------------------------------------------- */

static void
test_identify(void)
{
	static const uint32_t others[] = { 0, 0xFFFFFFFF, 0x0040A260, 0x0040A26B, 0x0040A27B, 0x0040A271 };
	struct model m;
	struct cs40l27 c;

	for (uint32_t rev = 0; rev < 256; rev++) {
		bool known = rev == 0xA1 || rev == 0xB0 || rev == 0xB1 || rev == 0xB2;
		fresh(&m, &c);
		m.r[REVID] = rev | 0x5500;
		m.r[DEVID] |= 0x77000000;
		m.map = rev == 0xB2 ? b2_map : b1_map;
		const char *why = cs40l27_identify(&c);
		CHECK((why == NULL) == known && (c.rom != NULL) == known && c.revision == rev && c.device == 0x40A270,
		    "revision %x: %s", rev, why);
		why = cs40l27_wake(&c);
		CHECK((why == NULL) == known && m.sins == 0, "revision %x woken: %s", rev, why);
	}
	for (unsigned i = 0; i < sizeof(others) / sizeof(others[0]); i++) {
		fresh(&m, &c);
		m.r[DEVID] = others[i];
		CHECK(cs40l27_identify(&c) != NULL && c.rom == NULL, "device %x taken", others[i]);
		CHECK(cs40l27_wake(&c) != NULL && cs40l27_play(&c, 0, 0) != NULL && m.messages == 2, "device %x touched", others[i]);
	}
}

static void
test_wake(void)
{
	struct model m;
	struct cs40l27 c;

	ready(&m, &c);
	CHECK(m.sins == 0 && m.waves == 0, "waking moved something");
	CHECK(m.r[REFCLK] == 0x810 && m.r[VBST1] == 40 && m.r[VBST2] == 5 && m.r[IPK] == 14 && m.r[DCM] == 0x50 &&
	    m.r[DAC] == 0x11330000 && m.r[EINT] == 0x008E8000 && m.r[PRESS] == 0x1FF && m.r[RELEASE] == 0x1FF,
	    "after waking: %x %x %x %x %x %x %x %x %x", m.r[REFCLK], m.r[VBST1], m.r[VBST2], m.r[IPK], m.r[DCM], m.r[DAC],
	    m.r[EINT], m.r[PRESS], m.r[RELEASE]);
	int before = m.messages;
	CHECK(cs40l27_wake(&c) == NULL && m.messages == before, "woken twice");
	/* slow to stay awake, slow to take commands, by either way of saying so */
	for (unsigned slow = 0; slow < 8; slow++) {
		for (unsigned lag = 0; lag < 5; lag++) {
			for (int active = 0; active < 2; active++) {
				fresh(&m, &c);
				m.slow = m.slow_left = slow;
				m.lag = lag;
				m.goes_active = active;
				bool want = slow < 5 && lag < 3;
				CHECK(cs40l27_identify(&c) == NULL, "identify");
				CHECK((cs40l27_wake(&c) == NULL) == want && c.awake == want && m.sins == 0, "slow %u lag %u active %d", slow, lag, active);
			}
		}
	}
	fresh(&m, &c);
	m.slow = m.slow_left = 4;
	CHECK(cs40l27_identify(&c) == NULL && cs40l27_wake(&c) == NULL && m.slept_ms >= 20, "no time given to wake: %u ms", m.slept_ms);
	/* a program that does not run */
	for (uint32_t s = 0; s < 6; s++) {
		fresh(&m, &c);
		m.r[PROGRAM] = s;
		CHECK(cs40l27_identify(&c) == NULL && (cs40l27_wake(&c) == NULL) == (s == 2), "program state %u", s);
	}
	/* a register that does not take what it is told */
	static const int stuck[] = { REFCLK, VBST1, VBST2, IPK, DCM, DAC };
	for (unsigned i = 0; i < sizeof(stuck) / sizeof(stuck[0]); i++) {
		fresh(&m, &c);
		m.stuck = stuck[i];
		CHECK(cs40l27_identify(&c) == NULL && cs40l27_wake(&c) != NULL && !c.awake, "register %d stuck and not seen", stuck[i]);
		CHECK(cs40l27_play(&c, 0, 0) != NULL && m.waves == 0, "a wave with register %d stuck", stuck[i]);
	}
}

static void
test_play(void)
{
	struct model m;
	struct cs40l27 c;
	uint32_t last = 0;

	ready(&m, &c);
	for (uint32_t s = 0; s <= 10500; s += 25) {
		uint32_t want = 40 + (s > 10000 ? 10000 : s) * 70 / 10000;
		const char *why = cs40l27_play(&c, s % 39, s);
		CHECK(why == NULL && m.last_wave == s % 39 && m.playing && c.playing, "strength %u: %s", s, why);
		CHECK(m.wave_vbst == want && m.wave_vbst >= last, "strength %u: boost code %u, want %u", s, m.wave_vbst, want);
		CHECK(cs40l27_boost_mv(s) == 2500 + 50 * want && cs40l27_boost_mv(s) <= 8000, "strength %u: %u mV", s, cs40l27_boost_mv(s));
		last = m.wave_vbst;
	}
	CHECK(cs40l27_play(&c, 0, 0xFFFFFFFF) == NULL && m.wave_vbst == 110, "the strongest is 8 V");
	CHECK(m.stops == m.waves - 1 && m.sins == 0, "%u waves, %u stops, %u sins", m.waves, m.stops, m.sins);
	unsigned waves = m.waves;
	CHECK(cs40l27_play(&c, 39, 100) != NULL && cs40l27_play(&c, 0x05000000 - 0x01800000, 100) != NULL && m.waves == waves,
	    "a wave that is not there");
	CHECK(cs40l27_stop(&c) == NULL && !m.playing && !c.playing, "stop");
	unsigned stops = m.stops;
	CHECK(cs40l27_stop(&c) == NULL && m.stops == stops, "a stop with nothing playing");

	/* asleep and awake again: everything set anew */
	for (unsigned nap = 0; nap < 4; nap++) {
		m.nap = nap;
		CHECK(cs40l27_play(&c, 3, 9000) == NULL, "before sleep");
		CHECK(cs40l27_sleep(&c) == NULL && !m.playing && m.hibernating && !c.awake, "sleep");
		CHECK(cs40l27_play(&c, 3, 9000) != NULL && m.hibernating, "a wave from a sleeping chip");
		int before = m.messages;
		CHECK(cs40l27_sleep(&c) == NULL && m.messages == before, "asleep already");
		const char *why = cs40l27_wake(&c);
		CHECK((why == NULL) == (nap < 3), "woken after %u messages missed: %s", nap, why);
		m.deaf = 0;
		CHECK(cs40l27_wake(&c) == NULL && cs40l27_play(&c, 3, 9000) == NULL && cs40l27_stop(&c) == NULL, "after sleep");
	}
	CHECK(m.sins == 0, "sins after sleep");
}

static void
test_faults(void)
{
	static const uint32_t faults[] = { 1u << 20, 1u << 21, 1u << 22, 1u << 26, 1u << 27, 1u << 28 };
	struct model m;
	struct cs40l27 c;
	const char *said[6];

	ready(&m, &c);
	CHECK(cs40l27_check(&c) == NULL && c.faults == 0, "no faults");
	for (unsigned bit = 0; bit < 32; bit++) {
		bool fault = false;
		m.r[EINT] = 1u << bit;
		for (unsigned i = 0; i < 6; i++) {
			fault = fault || faults[i] == 1u << bit;
		}
		CHECK((cs40l27_check(&c) != NULL) == fault && c.faults == (fault ? 1u << bit : 0), "event bit %u", bit);
	}
	for (unsigned i = 0; i < 6; i++) {
		m.r[EINT] = faults[i];
		said[i] = cs40l27_check(&c);
		for (unsigned j = 0; j < i; j++) {
			CHECK(said[i] == NULL || strcmp(said[i], said[j]) != 0, "two faults told alike: %s", said[i]);
		}
		/* one left from before is cleared; one that comes back stops the start */
		fresh(&m, &c);
		m.r[EINT] = faults[i];
		CHECK(cs40l27_identify(&c) == NULL && cs40l27_wake(&c) == NULL, "an old fault kept the chip down");
		fresh(&m, &c);
		m.returns = faults[i];
		CHECK(cs40l27_identify(&c) == NULL && cs40l27_wake(&c) != NULL && c.faults == faults[i], "a lasting fault let through");
		m.returns = 0;
		m.r[EINT] = 0;
	}
	CHECK(strstr(said[4], "output is shorted") && strstr(said[3], "hot") && strstr(said[5], "steady") &&
	    strstr(said[2], "boost is shorted") && strstr(said[0], "over") && strstr(said[1], "under"), "a fault by another's name");
}

/* the bus failing at every message in turn, for good or for a moment: never a sin, never a success that is not one */
static void
test_bus(void)
{
	static const int counts[] = { 1, 2, 3, 100000 };

	for (unsigned k = 0; k < 4; k++) {
		for (int at = 0; at < 60; at++) {
			struct model m;
			struct cs40l27 c;
			fresh(&m, &c);
			m.fail_from = at;
			m.fail_count = counts[k];
			const char *why = cs40l27_identify(&c);
			why = why != NULL ? why : cs40l27_wake(&c);
			why = why != NULL ? why : cs40l27_play(&c, 5, 5000);
			CHECK(!m.playing || c.playing, "message %d: a wave plays and is not known to", at);
			const char *stop = cs40l27_stop(&c);
			CHECK(stop != NULL || !m.playing, "message %d: said to be stopped and is not", at);
			CHECK(!m.playing || c.playing, "message %d: a stop that failed is forgotten", at);
			CHECK((stop == NULL) == !c.playing, "message %d: a stop said one thing and kept another", at);
			CHECK(m.sins == 0, "message %d: %u sins", at, m.sins);
			CHECK(counts[k] >= 3 || (why == NULL && stop == NULL && m.waves == 1), "message %d missed %d times: %s", at, counts[k], why);
			CHECK(m.waves == 1 || why != NULL, "message %d: success with no wave", at);
		}
	}
}

/* every register the model knows and a great many it does not, with every kind of value, against the list by hand */
static bool
by_hand(uint32_t reg, uint32_t was, uint32_t v)
{
	switch (reg) {
	case 0x13020:   return v == 0x02000003 || v == 0x02000004 || v == 0x05000000 || (v >= 0x01800000 && v <= 0x01800026);
	case 0x2C04:    return v == (was | 0x800);
	case 0x3800:    return v >= 40 && v <= 110;
	case 0x3804:    return v == (was | 4);
	case 0x3808:    return v == 14;
	case 0x381C:    return v == (was & ~1u);
	case 0x7404:    return v == (was | 0x10000000);
	case 0x10010:   return v == 0x1C700000;
	case 0x02806FB0:
	case 0x02806FB4: return v == 0x1FF;
	default:        return false;
	}
}

static void
test_list(void)
{
	static const uint32_t values[] = { 0, 1, 14, 39, 40, 110, 111, 0xAA, 0x1FF, 0x55, 0xAA55, 0x800, 0x810, 0x10000000,
		0x11330000, 0x1C700000, 0xFFFFFFFF, 0x02000001, 0x02000003, 0x02000004, 0x02000005, 0x03000008, 0x05000000,
		0x05000001, 0x01800000, 0x01800026, 0x01800027, 0x01800080, 0x07000000, 0x07000004, 0x0D000000, 0x0E000000 };
	static const uint32_t bases[] = { 0x0, 0x02000000, 0x02800000, 0x02806F00, 0x02BC1000, 0x02C00000, 0x03800000 };
	unsigned allowed = 0;

	for (unsigned b = 0; b < sizeof(bases) / sizeof(bases[0]); b++) {
		for (uint32_t off = 0; off < 0x14000; off += 4) {
			uint32_t reg = bases[b] + off;
			for (unsigned i = 0; i < sizeof(values) / sizeof(values[0]); i++) {
				static const uint32_t held[] = { 0, 0x10, 0x51, 0x811, 0x01330000 };
				for (unsigned h = 0; h < sizeof(held) / sizeof(held[0]); h++) {
					uint32_t v = h == 0 ? values[i] : i < 16 ? held[h] ^ values[i] : held[h] | values[i];
					bool may = cs40l27_may_write(&cs40l27_roms[3], reg, held[h], v);
					CHECK(may == by_hand(reg, held[h], v), "%x held %x := %x: %d", reg, held[h], v, may);
					allowed += may;
				}
			}
		}
	}
	CHECK(allowed > 30, "%u writes allowed: nothing tried", allowed);
	CHECK(!cs40l27_may_write(NULL, 0x02806FB0, 0, 0x1FF), "a ROM's address with no ROM known");
	/* and one that is refused never reaches the bus */
	struct model m;
	struct cs40l27 c;
	ready(&m, &c);
	int before = m.messages;
	CHECK(cs40l27_put(&c, 0x40, 0, 0x55) != NULL && cs40l27_put(&c, 0x02BC1000, 0, 0x80) != NULL &&
	    cs40l27_put(&c, 0x13020, 0, 0x07000000) != NULL && cs40l27_put(&c, 0x3800, 0, 111) != NULL && m.messages == before,
	    "a refused write reached the bus");
}

/* the limits as a driver gets them, and iOS playing at its loudest for 5 s through the shared rules */
static void
test_limits(void)
{
	struct model m;
	struct cs40l27 c;
	struct haptic_run run = { 0 };
	unsigned longest = 0, length = 0, driven = 0;

	CHECK(cs40l27_limits.run_ms_hard == 1000 && cs40l27_limits.run_ms_default == 500 && CS40L27_SLICE_MS <= 100, "the lengths");
	CHECK(cs40l27_boost_mv(haptic_cap(&cs40l27_limits, 0)) == 6600 && cs40l27_boost_mv(haptic_cap(&cs40l27_limits, ~0u)) == 8000,
	    "the usual cap 6.6 V, the hardest 8 V");
	ready(&m, &c);
	for (unsigned ms = 0; ms < 5000; ms++) {
		uint64_t t = 1000000u + ms * 1000u;
		uint32_t strength = 0;
		if (haptic_step(&cs40l27_limits, &run, t, t, 32768, &strength) == HAPTIC_GO) {
			if (length % CS40L27_SLICE_MS == 0) {
				CHECK(cs40l27_play(&c, 0, strength) == NULL && m.wave_vbst == 82, "ms %u: boost code %u", ms, m.wave_vbst);
			}
			length++;
			driven++;
			longest = length > longest ? length : longest;
		} else {
			CHECK(cs40l27_stop(&c) == NULL && !m.playing, "ms %u: still", ms);
			length = 0;
		}
	}
	CHECK(longest == 500 && driven == 2500 && m.waves == 25 && m.sins == 0, "longest %u ms, driven %u of 5000, %u waves", longest,
	    driven, m.waves);
}

int
main(void)
{
	test_identify();
	test_wake();
	test_play();
	test_faults();
	test_bus();
	test_list();
	test_limits();
	printf("cs40l27_test: %lu checks, %lu failed\n", checks, failures);
	return failures != 0;
}
