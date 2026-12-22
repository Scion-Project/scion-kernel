/*
 * The Galaxy S9's microphones on a computer (tools/mic-test.sh):
 *   the CS47L93's steps (drivers/audio/codec/cs47l93/hakios.cs47l93_mic.h): powering the main microphone writes exactly what a
 *   phone logged, in its order; from any set of microphones on to any set wanted, an enabled input never loses its
 *   supply, nothing but the microphones' registers is touched, and with none wanted every MICBIAS ends off; no volume
 *   leaves above its cap whatever is asked;
 *   the level's numbers (drivers/audio/hakios.mic_level.h): a full-scale tone, a silent room's noise at the level the
 *   phone logged, zeroes, a tone and noise as a sample shifted down 8 bits would leave them, clipping.
 * tools/mic-test.sh also builds this against deliberately broken copies of both headers, each of which must fail.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hakios.cs47l93_mic.h"
#include "hakios.cs47l93_micd.h"
#include "hakios.mic_level.h"

static int failures;

#define CHECK(cond, ...) do { \
	if (!(cond)) { \
	        failures++; \
	        printf("FAIL %s:%d: ", __FILE__, __LINE__); \
	        printf(__VA_ARGS__); \
	        printf("\n"); \
	} \
} while (0)

/* ---- the codec's registers, made up: 16 bits each, IN_VU reading back 0 ------------------------------------------------- */

static uint16_t regs[0x2000];

static void
apply(const struct cs47l93_op *op)
{
	uint16_t v = (uint16_t)((regs[op->reg] & ~op->mask) | (op->value & op->mask));

	if (op->reg >= 0x0311 && op->reg <= 0x032F && (op->reg & 7) == 1) {
		v &= (uint16_t)~CS47L93_IN_VU;          /* ADC_DIGITAL_VOLUME_nL: IN_VU is taken, not kept */
	}
	regs[op->reg] = v;
}

/* a register the microphones may write */
static bool
allowed(uint16_t reg)
{
	return reg == CS47L93_MIC_CHARGE_PUMP_1 || reg == CS47L93_LDO2_CONTROL_1 || (reg >= 0x0218 && reg <= 0x021E) ||
	       reg == CS47L93_INPUT_ENABLES || (reg >= 0x0310 && reg <= 0x032F) || (reg >= 0x0700 && reg <= 0x070F);
}

/* an input that is enabled has its switch and its regulator on */
static bool
supplied(void)
{
	for (unsigned m = 1; m < CS47L93_MIC_COUNT; m++) {
		const struct cs47l93_mic_desc *d = cs47l93_mic_desc(m);

		if ((regs[CS47L93_INPUT_ENABLES] & d->ena) && (!(regs[d->sw] & d->sw_ena) || !(regs[d->bias] & CS47L93_BIAS_ENA))) {
			return false;
		}
	}
	return true;
}

/* what the boot's step 5 logged on a phone (iOS 27, 9 November): each register before and after, in the order written */
static const struct { uint16_t reg, before, after; } logged[] = {
	{ 0x0213, 0x03e4, 0x0484 }, { 0x0200, 0x0006, 0x0005 }, { 0x0218, 0x00e6, 0x8065 }, { 0x021c, 0x2222, 0x2223 },
	{ 0x0320, 0x0000, 0x8800 }, { 0x0322, 0x0500, 0x0500 }, { 0x0321, 0x0090, 0x0090 }, { 0x0300, 0x0000, 0x0020 },
};
#define LOGGED (sizeof(logged) / sizeof(logged[0]))

static void
test_logged(void)
{
	struct cs47l93_op ops[CS47L93_MIC_OPS_MAX];
	struct cs47l93_mic_gains g = { .main_vol = CS47L93_MIC_VOL_DEFAULT };
	unsigned n, waited = 0;

	memset(regs, 0, sizeof(regs));
	for (unsigned i = 0; i < LOGGED; i++) {
		regs[logged[i].reg] = logged[i].before;
	}
	n = cs47l93_micvdd_ops(ops, CS47L93_MIC_OPS_MAX);
	n += cs47l93_mics_ops(0, CS47L93_MIC_BIT(CS47L93_MIC_MAIN), &g, ops + n, CS47L93_MIC_OPS_MAX - n);
	CHECK(n == LOGGED, "the main microphone's power-up is %u steps, the phone logged %u", n, (unsigned)LOGGED);
	for (unsigned i = 0; i < n && i < LOGGED; i++) {
		CHECK(ops[i].reg == logged[i].reg, "step %u writes %04x, the phone's step wrote %04x", i, ops[i].reg, logged[i].reg);
		apply(&ops[i]);
		CHECK(regs[ops[i].reg] == logged[i].after, "step %u: %04x reads %04x after it, the phone logged %04x", i, ops[i].reg,
		    regs[ops[i].reg], logged[i].after);
		CHECK((regs[ops[i].reg] & ops[i].verify) == (ops[i].value & ops[i].verify), "step %u would not read back", i);
		waited += ops[i].wait_ms;
	}
	CHECK(ops[1].wait_ms == 3 && ops[3].wait_ms == 5 && ops[7].wait_ms == 20 && waited == 28,
	    "the waits are not the driver's 3, 5 and 20 ms (%u ms in all)", waited);
	CHECK(supplied(), "the main microphone is enabled without its supply");
}

static void
test_transitions(void)
{
	const uint32_t all = (1u << CS47L93_MIC_COUNT) - 2;     /* every microphone's bit */
	struct cs47l93_mic_gains g = { .main_vol = 0xFF, .top_vol = 0xFF };      /* (asked far too loud: see test_caps) */

	for (uint32_t have = 0; have <= all; have += 2) {
		for (uint32_t want = 0; want <= all; want += 2) {
			struct cs47l93_op ops[CS47L93_MIC_OPS_MAX];
			unsigned n;

			memset(regs, 0, sizeof(regs));
			n = cs47l93_mics_ops(0, have, &g, ops, CS47L93_MIC_OPS_MAX);
			for (unsigned i = 0; i < n; i++) {
				apply(&ops[i]);
			}
			n = cs47l93_mics_ops(have, want, &g, ops, CS47L93_MIC_OPS_MAX);
			CHECK(n <= CS47L93_MIC_OPS_MAX, "%#x -> %#x needs %u steps, more than there is room for", have, want, n);
			CHECK(have != want || n == 0, "%#x -> itself writes %u registers", have, n);
			for (unsigned i = 0; i < n && i < CS47L93_MIC_OPS_MAX; i++) {
				CHECK(allowed(ops[i].reg), "%#x -> %#x writes %04x, not a microphone's register", have, want, ops[i].reg);
				CHECK(ops[i].verify != 0 && (ops[i].verify & ~ops[i].mask) == 0, "%#x -> %#x: step %u (%s) is not read back",
				    have, want, i, ops[i].what);
				apply(&ops[i]);
				CHECK(supplied(), "%#x -> %#x: after step %u (%s) an enabled input has no supply", have, want, i,
				    ops[i].what);
			}
			for (unsigned m = 1; m < CS47L93_MIC_COUNT; m++) {
				const struct cs47l93_mic_desc *d = cs47l93_mic_desc(m);
				bool wanted = (want & CS47L93_MIC_BIT(m)) != 0;

				CHECK(!!(regs[CS47L93_INPUT_ENABLES] & d->ena) == wanted, "%#x -> %#x: %s is %s", have, want, d->name,
				    wanted ? "not enabled" : "left enabled");
				CHECK(!!(regs[d->sw] & d->sw_ena) == wanted, "%#x -> %#x: the switch of %s is %s", have, want, d->name,
				    wanted ? "off" : "left on");
				CHECK(!!(regs[d->bias] & CS47L93_BIAS_ENA) == cs47l93_mics_use_bias(want, d->bias),
				    "%#x -> %#x: the regulator of %s is in the wrong state", have, want, d->name);
				CHECK(!wanted || (regs[d->vol] & 0xFF) <= CS47L93_MIC_VOL_MAX, "%#x -> %#x: %s leaves at volume %#x",
				    have, want, d->name, regs[d->vol] & 0xFF);
			}
			if (want == 0) {
				/* the rule: nothing records, no microphone has power */
				CHECK((regs[CS47L93_MIC_BIAS_CTRL_1] & CS47L93_BIAS_ENA) == 0 && (regs[CS47L93_MIC_BIAS_CTRL_1 + 1] &
				    CS47L93_BIAS_ENA) == 0 && regs[CS47L93_INPUT_ENABLES] == 0, "%#x -> nothing: a MICBIAS or an input is left on",
				    have);
			}
		}
	}
}

static void
test_caps(void)
{
	struct cs47l93_op ops[CS47L93_MIC_OPS_MAX];
	uint16_t before;
	unsigned n;

	CHECK(cs47l93_mic_vol_ok(CS47L93_MIC_VOL_DEFAULT) && cs47l93_mic_vol_ok(CS47L93_MIC_VOL_MAX) && cs47l93_mic_vol_ok(0),
	    "a volume up to the cap is refused");
	CHECK(!cs47l93_mic_vol_ok(CS47L93_MIC_VOL_MAX + 1) && !cs47l93_mic_vol_ok(0xBF) && !cs47l93_mic_vol_ok(0xFFFFFFFFu),
	    "a volume above the cap is taken");
	CHECK(CS47L93_MIC_VOL_MAX == 154, "the cap is not the top of Android's main-microphone range (154: +13 dB)");
	CHECK(cs47l93_mic_vol_tenths_db(CS47L93_MIC_VOL_DEFAULT) == 80 && cs47l93_mic_vol_tenths_db(CS47L93_MIC_VOL_MAX) == 130,
	    "the volume's dB are wrong");
	for (uint32_t ask = 0; ask <= 0x1FF; ask++) {
		struct cs47l93_mic_gains g = { .main_vol = ask, .top_vol = ask };

		CHECK(cs47l93_mic_vol_of(CS47L93_MIC_TOP, &g) <= CS47L93_MIC_VOL_MAX && (ask > CS47L93_MIC_VOL_MAX ||
		    cs47l93_mic_vol_of(CS47L93_MIC_TOP, &g) == ask), "asked %#x for the top microphone, the step carries %#x", ask,
		    cs47l93_mic_vol_of(CS47L93_MIC_TOP, &g));

		CHECK(cs47l93_mic_vol_of(CS47L93_MIC_MAIN, &g) <= CS47L93_MIC_VOL_MAX, "asked %#x, the step carries more than the cap",
		    ask);
		CHECK(ask > CS47L93_MIC_VOL_MAX || cs47l93_mic_vol_of(CS47L93_MIC_MAIN, &g) == ask, "asked %#x, another volume leaves",
		    ask);
	}
	/* the slots: the main microphone is source 0x14 (IN3L), nothing is 0; only AIF1TX1's and AIF1TX2's mixers */
	memset(regs, 0, sizeof(regs));
	n = cs47l93_slot_ops(0, CS47L93_MIC_MAIN, ops, CS47L93_MIC_OPS_MAX);
	n += cs47l93_slot_ops(1, CS47L93_MIC_NONE, ops + n, CS47L93_MIC_OPS_MAX - n);
	for (unsigned i = 0; i < n; i++) {
		CHECK(allowed(ops[i].reg), "a slot writes %04x", ops[i].reg);
		apply(&ops[i]);
	}
	CHECK(n == 4 && regs[0x0700] == 0x14 && regs[0x0701] == 0x80 && regs[0x0708] == 0x00 && regs[0x0709] == 0x80,
	    "the slots' mixers read %04x %04x %04x %04x", regs[0x0700], regs[0x0701], regs[0x0708], regs[0x0709]);
	before = regs[0x0710];
	(void)cs47l93_slot_ops(7, CS47L93_MIC_MAIN, ops, CS47L93_MIC_OPS_MAX);
	CHECK(ops[0].reg == 0x0708 && regs[0x0710] == before, "a slot past the second reaches another mixer (%04x)", ops[0].reg);
	/* a capture's word */
	CHECK(cs47l93_capture_word(CS47L93_MIC_MAIN, CS47L93_MIC_MAIN) != 0 && cs47l93_capture_word(0, 0) != 0,
	    "a capture's word reads as no capture");
	CHECK(cs47l93_capture_mics(0) == 0 && cs47l93_capture_mics(cs47l93_capture_word(CS47L93_MIC_MAIN, CS47L93_MIC_NONE)) ==
	    CS47L93_MIC_BIT(CS47L93_MIC_MAIN), "the microphones of a capture's word are wrong");
	CHECK(cs47l93_capture_slot(cs47l93_capture_word(CS47L93_MIC_MAIN, 200), 1) == CS47L93_MIC_NONE &&
	    cs47l93_capture_mics(cs47l93_capture_word(200, 200)) == 0, "a microphone that does not exist is taken");
}

/*
 * The top microphone. No phone has logged its registers: its steps are held against the main microphone's, which a
 * phone has, register for register (IN4L's are IN3L's + 8, its switch is MICBIAS1's B where the main one's is A, its
 * mixer source 0x16 where the main one's is 0x14: madera's registers.h and the S9's device tree, read for facts), and
 * against the rule that the main microphone is not disturbed when the top one comes and goes.
 */
static void
test_top(void)
{
	struct cs47l93_op ops[CS47L93_MIC_OPS_MAX], main_ops[CS47L93_MIC_OPS_MAX];
	struct cs47l93_mic_gains g = { .main_vol = CS47L93_MIC_VOL_DEFAULT, .top_vol = CS47L93_MIC_TOP_VOL_DEFAULT };
	const uint32_t main_bit = CS47L93_MIC_BIT(CS47L93_MIC_MAIN), top_bit = CS47L93_MIC_BIT(CS47L93_MIC_TOP);
	unsigned n, k;

	memset(regs, 0, sizeof(regs));
	for (unsigned i = 0; i < LOGGED; i++) {
		regs[logged[i].reg] = logged[i].after;          /* the boot's step 5 is done: the main microphone is on */
	}
	regs[0x032A] = 0x0500;                                  /* (DMIC4L_CONTROL's default, as DMIC3L's) */
	k = cs47l93_mics_ops(0, main_bit, &g, main_ops, CS47L93_MIC_OPS_MAX);
	n = cs47l93_mics_ops(main_bit, main_bit | top_bit, &g, ops, CS47L93_MIC_OPS_MAX);
	/* the main one's steps without the regulator (it is on): the same steps on the top one's registers */
	CHECK(n == k - 1, "the top microphone comes on in %u steps, the main one in %u with its regulator", n, k);
	for (unsigned i = 0; i < n && i + 1 < k; i++) {
		const struct cs47l93_op *m = &main_ops[i + 1];

		CHECK(ops[i].reg != CS47L93_MIC_BIAS_CTRL_1, "the regulator, which is on, is written again");
		CHECK(ops[i].wait_ms == m->wait_ms, "step %u waits %u ms, the main one's %u", i, ops[i].wait_ms, m->wait_ms);
		if (m->reg == CS47L93_MIC_BIAS_CTRL_5) {
			CHECK(ops[i].reg == CS47L93_MIC_BIAS_CTRL_5 && ops[i].mask == 0x0030 && ops[i].value == 0x0030,
			    "the top microphone's switch is not MICBIAS1's B (%04x, mask %04x)", ops[i].reg, ops[i].mask);
		} else if (m->reg == CS47L93_INPUT_ENABLES) {
			CHECK(ops[i].reg == CS47L93_INPUT_ENABLES && ops[i].mask == 0x0080 && ops[i].value == 0x0080,
			    "the top microphone's enable is not IN4L's (mask %04x)", ops[i].mask);
		} else {
			CHECK(ops[i].reg == m->reg + 8 && ops[i].mask == m->mask, "step %u writes %04x, the main one's writes %04x", i,
			    ops[i].reg, m->reg);
			CHECK(m->reg == CS47L93_ADC_DIGITAL_VOLUME_3L || ops[i].value == m->value, "step %u's value is not the main one's", i);
		}
		apply(&ops[i]);
		CHECK(supplied(), "after step %u an enabled input has no supply", i);
	}
	CHECK(regs[0x021c] == 0x2233 && regs[0x0328] == 0x8800 && regs[0x032A] == 0x0500 && regs[0x0329] == 0x008F &&
	    regs[0x0300] == 0x00A0, "with both on: 021c %04x, 0328 %04x, 032a %04x, 0329 %04x, 0300 %04x", regs[0x021c], regs[0x0328],
	    regs[0x032A], regs[0x0329], regs[0x0300]);
	CHECK(regs[0x0218] == 0x8065 && regs[0x0320] == 0x8800 && regs[0x0321] == 0x0090, "the main microphone was disturbed");
	/* and off again: the main one as it was, the regulator still on */
	n = cs47l93_mics_ops(main_bit | top_bit, main_bit, &g, ops, CS47L93_MIC_OPS_MAX);
	for (unsigned i = 0; i < n; i++) {
		apply(&ops[i]);
	}
	CHECK(n == 2 && regs[0x0300] == 0x0020 && regs[0x021c] == 0x2223 && regs[0x0218] == 0x8065,
	    "the top microphone off: %u steps, 0300 %04x, 021c %04x, 0218 %04x", n, regs[0x0300], regs[0x021c], regs[0x0218]);
	/* the top one alone (the main one switched off while idle): the regulator comes on for it, and goes with it */
	memset(regs, 0, sizeof(regs));
	n = cs47l93_mics_ops(0, top_bit, &g, ops, CS47L93_MIC_OPS_MAX);
	for (unsigned i = 0; i < n; i++) {
		apply(&ops[i]);
		CHECK(supplied(), "the top microphone alone: after step %u it is enabled without its supply", i);
	}
	CHECK((regs[0x0218] & 0x81E1) == 0x8061 && regs[0x0300] == 0x0080, "the top microphone alone: 0218 %04x, 0300 %04x",
	    regs[0x0218], regs[0x0300]);
	/* its slot */
	n = cs47l93_slot_ops(1, CS47L93_MIC_TOP, ops, CS47L93_MIC_OPS_MAX);
	CHECK(n == 2 && ops[0].reg == 0x0708 && ops[0].value == 0x16, "the top microphone on the second slot: %04x <- %#x", ops[0].reg,
	    ops[0].value);
	CHECK(cs47l93_capture_mics(cs47l93_capture_word(CS47L93_MIC_MAIN, CS47L93_MIC_TOP)) == (main_bit | top_bit) &&
	    cs47l93_capture_mics(cs47l93_capture_word(CS47L93_MIC_TOP, CS47L93_MIC_TOP)) == top_bit,
	    "the microphones of a capture's word with the top one are wrong");
	CHECK(CS47L93_MIC_TOP_VOL_DEFAULT == 143 && CS47L93_MIC_TOP_VOL_DEFAULT <= CS47L93_MIC_VOL_MAX,
	    "the top microphone's volume is not Android's (143: +7.5 dB)");
}

/* ---- the level ------------------------------------------------------------------------------------------------------ */

static uint64_t seed = 0x9E3779B97F4A7C15ull;

static double
uniform(void)
{
	seed ^= seed << 13;
	seed ^= seed >> 7;
	seed ^= seed << 17;
	return ((double)(seed >> 11) + 0.5) / 9007199254740992.0;
}

static double
gauss(void)
{
	return sqrt(-2.0 * log(uniform())) * cos(2.0 * M_PI * uniform());
}

/* ---- a wired headset's microphone (IN1L's B pins, MICBIAS2) ---------------------------------------------------------------- */

static void
test_headset(void)
{
	struct cs47l93_op ops[CS47L93_MIC_OPS_MAX];
	struct cs47l93_mic_gains g = { .main_vol = CS47L93_MIC_VOL_DEFAULT, .top_vol = CS47L93_MIC_TOP_VOL_DEFAULT };
	const uint32_t main_bit = CS47L93_MIC_BIT(CS47L93_MIC_MAIN), set_bit = CS47L93_MIC_BIT(CS47L93_MIC_HEADSET);
	unsigned n, on_at = 0, sw_at = 0, bias_at = 0;

	memset(regs, 0, sizeof(regs));
	for (unsigned i = 0; i < LOGGED; i++) {
		regs[logged[i].reg] = logged[i].after;          /* the main microphone is on */
	}
	regs[0x0219] = 0x00E6;                                  /* (MICBIAS2 as MICBIAS1 was before the boot: off, discharged) */
	regs[0x021E] = 0x2222;
	regs[0x0310] = 0x0480;                                  /* (IN1L_CONTROL with the digital mode's bit set: it must go) */
	n = cs47l93_mics_ops(main_bit, main_bit | set_bit, &g, ops, CS47L93_MIC_OPS_MAX);
	CHECK(n == 5, "the headset's microphone comes on in %u steps, not 5 (regulator, switch, input, volume, enable)", n);
	for (unsigned i = 0; i < n && i < CS47L93_MIC_OPS_MAX; i++) {
		CHECK(allowed(ops[i].reg), "step %u writes %04x, which is not a microphone's register", i, ops[i].reg);
		CHECK(ops[i].reg != CS47L93_MIC_BIAS_CTRL_1 && ops[i].reg != CS47L93_MIC_BIAS_CTRL_5 && ops[i].reg != 0x0312,
		    "step %u writes %04x: the built-in microphones' regulator, or a digital microphone's clock", i, ops[i].reg);
		if (ops[i].reg == 0x0219) {
			bias_at = i + 1;
		} else if (ops[i].reg == 0x021E) {
			sw_at = i + 1;
		} else if (ops[i].reg == CS47L93_INPUT_ENABLES) {
			on_at = i + 1;
		}
		apply(&ops[i]);
		CHECK(supplied(), "after step %u an enabled input has no supply", i);
	}
	CHECK(bias_at != 0 && sw_at > bias_at && on_at > sw_at, "the order is not regulator (%u), switch (%u), input (%u)", bias_at,
	    sw_at, on_at);
	/* MICBIAS2: 2.8 V (13), external capacitor, soft start, not bypassed, not discharged; its switch A; IN1L analogue on B */
	CHECK(regs[0x0219] == 0x81AD, "MIC_BIAS_CTRL_2 is %04x, not 81ad (as MICBIAS1: its discharge bit is left)", regs[0x0219]);
	CHECK(regs[0x021E] == 0x2223, "MIC_BIAS_CTRL_6 is %04x, not 2223", regs[0x021E]);
	CHECK(regs[0x0310] == (0x8000 | 0x4000 | (0x40 + 12) << 1), "IN1L_CONTROL is %04x, not c098 (filter, B pins, differential, "
	    "analogue, 12 dB)", regs[0x0310]);
	CHECK(regs[0x0311] == 0x0080, "ADC_DIGITAL_VOLUME_1L is %04x, not 0080 (0 dB, unmuted)", regs[0x0311]);
	CHECK(regs[0x0300] == 0x0022, "INPUT_ENABLES is %04x, not 0022", regs[0x0300]);
	CHECK(regs[0x0218] == 0x8065 && regs[0x021c] == 0x2223 && regs[0x0320] == 0x8800 && regs[0x0321] == 0x0090,
	    "the main microphone was disturbed");
	/* off again: the input, then the switch, then the regulator; nothing of it left on */
	n = cs47l93_mics_ops(main_bit | set_bit, main_bit, &g, ops, CS47L93_MIC_OPS_MAX);
	for (unsigned i = 0; i < n && i < CS47L93_MIC_OPS_MAX; i++) {
		apply(&ops[i]);
		CHECK(supplied(), "going off: after step %u an enabled input has no supply", i);
	}
	CHECK(n == 3 && regs[0x0300] == 0x0020 && (regs[0x021E] & 0x0001) == 0 && (regs[0x0219] & 0x0001) == 0,
	    "the headset's microphone off: %u steps, 0300 %04x, 021e %04x, 0219 %04x", n, regs[0x0300], regs[0x021E], regs[0x0219]);
	CHECK(regs[0x0218] == 0x8065 && regs[0x021c] == 0x2223, "the main microphone's supply went with the headset's");
	/* its amplifier: 12 dB, and never more than the cap whatever is asked */
	CHECK(CS47L93_HEADSET_PGA_DB == 12 && CS47L93_HEADSET_PGA_DB_MAX == 20, "the headset's amplifier is %u dB with a cap of %u, "
	    "not 12 and 20", CS47L93_HEADSET_PGA_DB, CS47L93_HEADSET_PGA_DB_MAX);
	for (unsigned db = 0; db <= 64; db++) {
		unsigned field = CS47L93_HEADSET_PGA(db) >> 1;

		CHECK((CS47L93_HEADSET_PGA(db) & ~0x00FEu) == 0 && field >= 0x40 && field <= 0x40 + 20 &&
		    field == 0x40 + (db < 20 ? db : 20), "%u dB asked: the amplifier's field is %#x", db, field);
	}
	CHECK(cs47l93_mic_vol_of(CS47L93_MIC_HEADSET, &g) == CS47L93_MIC_VOL_0DB, "the headset's digital volume is not 0 dB");
	/* its slot */
	n = cs47l93_slot_ops(0, CS47L93_MIC_HEADSET, ops, CS47L93_MIC_OPS_MAX);
	CHECK(n == 2 && ops[0].reg == 0x0700 && ops[0].value == 0x10, "the headset's microphone on the first slot: %04x <- %#x",
	    ops[0].reg, ops[0].value);
	CHECK(cs47l93_capture_mics(cs47l93_capture_word(CS47L93_MIC_HEADSET, CS47L93_MIC_HEADSET)) == set_bit,
	    "the microphones of a capture's word with the headset's are wrong");
}

/* ---- what is in the jack: the measurement's steps and its reading (hakios.cs47l93_micd.h) ---------------------------------- */

/* a register the measurement may write: the detector's, the clamp's override, MICBIAS2 and its switch */
static bool
micd_allowed(uint16_t reg)
{
	return reg == CS47L93_MIC_DETECT_1_CONTROL_0 || reg == CS47L93_MIC_DETECT_1_CONTROL_1 || reg == CS47L93_MICD_CLAMP_CONTROL ||
	       reg == CS47L93_MIC_BIAS_CTRL_2 || reg == CS47L93_MIC_BIAS_CTRL_6;
}

/* the steps made on the made-up registers; each one checked on its way */
static void
micd_run(const char *who, const struct cs47l93_op *ops, unsigned n)
{
	CHECK(n >= 1 && n <= CS47L93_MICD_OPS_MAX, "%s: %u steps", who, n);
	for (unsigned i = 0; i < n && i < CS47L93_MICD_OPS_MAX; i++) {
		CHECK(micd_allowed(ops[i].reg), "%s: step %u writes %04x, which is not the measurement's", who, i, ops[i].reg);
		CHECK(ops[i].verify != 0 && (ops[i].verify & ~ops[i].mask) == 0 && (ops[i].value & ~ops[i].mask) == 0,
		    "%s: step %u (%04x) is not read back, or writes outside its mask", who, i, ops[i].reg);
		apply(&ops[i]);
	}
}

static void
test_micd(void)
{
	struct cs47l93_op ops[CS47L93_MICD_OPS_MAX];
	unsigned n, bias_at = 0, sw_at = 0, ena_at = 0;

	/* the reading: the chip's value 64 or more is a microphone (or the open circuit taken for one); below, headphones */
	for (unsigned v = 0; v <= 0x7F; v++) {
		CHECK(cs47l93_micd_is_headset((uint16_t)v) == (v >= 64), "the ADC's value %u is read as %s", v,
		    cs47l93_micd_is_headset((uint16_t)v) ? "a headset" : "headphones");
		CHECK(cs47l93_micd_is_headset((uint16_t)(0xFF80 | v)) == (v >= 64), "the register's other bits change the reading of %u", v);
	}
	CHECK(cs47l93_micd_done(0x0002) && cs47l93_micd_done(0x0003) && !cs47l93_micd_done(0x0001) && !cs47l93_micd_done(0),
	    "the measurement's end is not MICD_VALID");
	CHECK(CS47L93_MICD_TIMEOUT_MS == 1000 && CS47L93_MICD_POLL_MS > 0 && CS47L93_MICD_POLL_MS <= 50, "the waits are not the "
	    "device tree's second in short looks");

	for (unsigned headset = 0; headset <= 1; headset++) {
		for (unsigned ovd = 0; ovd <= 1; ovd++) {
			const uint16_t clamp_was = (uint16_t)(0x0001 | (ovd ? CS47L93_MICD_CLAMP_OVD : 0));

			memset(regs, 0, sizeof(regs));
			for (unsigned i = 0; i < LOGGED; i++) {
				regs[logged[i].reg] = logged[i].after;          /* the main microphone is on (a recording may run) */
			}
			regs[0x0219] = 0x00E6;
			regs[0x021E] = 0x2222;
			regs[0x02A2] = 0x0010;
			regs[0x02A3] = 0x0008;                                  /* (a bit the measurement must leave alone) */
			regs[0x02C6] = clamp_was;
			n = cs47l93_micd_begin_ops(ops, CS47L93_MICD_OPS_MAX);
			micd_run("the start", ops, n);
			for (unsigned i = 0; i < n && i < CS47L93_MICD_OPS_MAX; i++) {
				if (ops[i].reg == CS47L93_MIC_BIAS_CTRL_2) {
					bias_at = i + 1;
				} else if (ops[i].reg == CS47L93_MIC_BIAS_CTRL_6) {
					sw_at = i + 1;
					CHECK(ops[i].wait_ms >= 5, "the bias is given %u ms before it is measured with", ops[i].wait_ms);
				} else if (ops[i].reg == CS47L93_MIC_DETECT_1_CONTROL_1) {
					ena_at = i + 1;
				}
			}
			CHECK(ops[0].reg == CS47L93_MICD_CLAMP_CONTROL, "the clamp's override is not the first thing taken off");
			CHECK(bias_at != 0 && sw_at > bias_at && ena_at > sw_at && ena_at == n, "the detector is not switched on last, "
			    "after MICBIAS2 (%u) and its switch (%u): %u of %u", bias_at, sw_at, ena_at, n);
			/* as Samsung's kernel leaves them for this phone: ADC mode, sense MICDET1, ground MICDET2; start 1, rate 7, MICBIAS2A */
			CHECK(regs[0x02A2] == 0x8001, "MIC_DETECT_1_CONTROL_0 is %04x, not 8001", regs[0x02A2]);
			CHECK(regs[0x02A3] == (0x1743 | 0x0008), "MIC_DETECT_1_CONTROL_1 is %04x, not 174b", regs[0x02A3]);
			CHECK(regs[0x02C6] == 0x0001, "MICD_CLAMP_CONTROL is %04x during the measurement, not 0001 (the mode kept)", regs[0x02C6]);
			CHECK(regs[0x0219] == 0x81AD && regs[0x021E] == 0x2223, "MICBIAS2 during the measurement: %04x, %04x", regs[0x0219],
			    regs[0x021E]);
			/* the reading */
			micd_run("the reading", ops, cs47l93_micd_read_ops(ops, CS47L93_MICD_OPS_MAX));
			CHECK(regs[0x02A3] == (0x1742 | 0x0008), "before the value is read MIC_DETECT_1_CONTROL_1 is %04x, not 174a", regs[0x02A3]);
			/* the end: MICBIAS2 off whatever was found; the override back unless a headset's microphone needs it off */
			micd_run("the end", ops, cs47l93_micd_end_ops(headset != 0, clamp_was, ops, CS47L93_MICD_OPS_MAX));
			CHECK((regs[0x0219] & 0x0001) == 0 && (regs[0x021E] & 0x0001) == 0, "MICBIAS2 is left on after the measurement "
			    "(%04x, %04x)", regs[0x0219], regs[0x021E]);
			CHECK(regs[0x02C6] == (headset ? 0x0001 : clamp_was), "after the measurement (%s, the override %s before) "
			    "MICD_CLAMP_CONTROL is %04x", headset ? "a headset" : "headphones", ovd ? "on" : "off", regs[0x02C6]);
			/* the plug pulled */
			micd_run("the plug pulled", ops, cs47l93_micd_gone_ops(clamp_was, ops, CS47L93_MICD_OPS_MAX));
			CHECK(regs[0x02C6] == clamp_was, "with the plug out MICD_CLAMP_CONTROL is %04x, not the %04x it was", regs[0x02C6],
			    clamp_was);
			/* and nothing of the recording was touched */
			CHECK(regs[0x0218] == 0x8065 && regs[0x021c] == 0x2223 && regs[0x0300] == 0x0020 && regs[0x0320] == 0x8800,
			    "the measurement disturbed the main microphone");
		}
	}
}

static void
test_level(void)
{
	struct mic_level l;
	enum mic_verdict v;

	/* nothing, and zeroes */
	mic_level_start(&l);
	CHECK(mic_level_verdict(&l) == MIC_NOTHING, "no samples: %s", mic_verdict_name(mic_level_verdict(&l)));
	for (int i = 0; i < 48000; i++) {
		mic_level_add(&l, 0);
	}
	CHECK(mic_level_verdict(&l) == MIC_ZEROES && mic_level_zero_permille(&l) == 1000, "zeroes: %s",
	    mic_verdict_name(mic_level_verdict(&l)));

	/* the codec's tone as the phone read it (iOS 16.5, 3 November): 1 kHz, peak 32751, RMS 23170 */
	mic_level_start(&l);
	for (int i = 0; i < 3 * 48000; i++) {
		mic_level_add(&l, (int32_t)lrint(32767.0 * sin(2.0 * M_PI * 1000.0 * (i + 0.25) / 48000.0)));
	}
	CHECK(mic_level_rms10(&l) / 10 >= 23160 && mic_level_rms10(&l) / 10 <= 23172 && l.peak <= 32767 && l.peak >= 32700,
	    "the tone reads RMS %u.%u, peak %u", mic_level_rms10(&l) / 10, mic_level_rms10(&l) % 10, l.peak);
	CHECK(mic_level_crossing_hz(&l, 48000) >= 999 && mic_level_crossing_hz(&l, 48000) <= 1001, "the tone's crossings: %u Hz",
	    mic_level_crossing_hz(&l, 48000));
	CHECK(mic_level_tilt_permille(&l) >= 16 && mic_level_tilt_permille(&l) <= 18, "the tone's tilt: %u",
	    mic_level_tilt_permille(&l));
	CHECK(mic_level_verdict(&l) == MIC_SOUND, "the tone: %s", mic_verdict_name(mic_level_verdict(&l)));

	/* a silent room as the phone heard it at night (iOS 27, 9 November): RMS 2, peak 9, 25687 of 143394 samples 0 */
	CHECK(abs((int)mic_level_noise_zero_permille(22) - 25687 * 1000 / 143394) <= 5,
	    "noise of RMS 2.2 should have %u zeroes in 1000; the phone counted %u", mic_level_noise_zero_permille(22),
	    25687 * 1000 / 143394);
	for (int sigma10 = 6; sigma10 <= 70; sigma10 += 4) {
		mic_level_start(&l);
		for (int i = 0; i < 143394; i++) {
			mic_level_add(&l, (int32_t)floor(gauss() * sigma10 / 10.0 + 0.5));
		}
		v = mic_level_verdict(&l);
		CHECK(v == MIC_FLOOR, "noise of RMS %d.%d (reads %u.%u, %u zeroes where noise has %u, peak %u, tilt %u): %s",
		    sigma10 / 10, sigma10 % 10, mic_level_rms10(&l) / 10, mic_level_rms10(&l) % 10, mic_level_zero_permille(&l),
		    mic_level_noise_zero_permille(mic_level_rms10(&l)), l.peak, mic_level_tilt_permille(&l), mic_verdict_name(v));
		CHECK(mic_level_tilt_permille(&l) >= 1900 && mic_level_tilt_permille(&l) <= 2100, "white noise's tilt: %u",
		    mic_level_tilt_permille(&l));
		/* (white noise crosses at a quarter of the rate, 12000 Hz; its exact zeroes hide some when it is this faint) */
		CHECK(mic_level_crossing_hz(&l, 48000) >= 5000, "white noise's crossings: %u Hz", mic_level_crossing_hz(&l, 48000));
	}
	mic_level_start(&l);
	for (int i = 0; i < 143394; i++) {
		mic_level_add(&l, (int32_t)floor(gauss() * 2.2));       /* (cut, not rounded, as a codec cuts 24 bits to 16) */
	}
	CHECK(mic_level_verdict(&l) == MIC_FLOOR && mic_level_rms10(&l) >= 18 && mic_level_rms10(&l) <= 30 && l.peak >= 7 &&
	    l.peak <= 14, "the night's noise reads RMS %u.%u, peak %u: %s", mic_level_rms10(&l) / 10, mic_level_rms10(&l) % 10,
	    l.peak, mic_verdict_name(mic_level_verdict(&l)));

	/* what a sample shifted down 8 bits (24 bits read as 16 of 32) would leave of the same room: not a live microphone */
	mic_level_start(&l);
	for (int i = 0; i < 143394; i++) {
		mic_level_add(&l, (int32_t)floor(gauss() * 2.2) >> 8);
	}
	v = mic_level_verdict(&l);
	CHECK(v == MIC_FAINT || v == MIC_ZEROES, "noise shifted down 8 bits (RMS %u.%u, peak %u): %s", mic_level_rms10(&l) / 10,
	    mic_level_rms10(&l) % 10, l.peak, mic_verdict_name(v));
	/* ... and of a voice-band tone at a twentieth of full scale: far too regular for its level */
	mic_level_start(&l);
	for (int i = 0; i < 143394; i++) {
		mic_level_add(&l, (int32_t)lrint(1638.0 * sin(2.0 * M_PI * 300.0 * i / 48000.0)) >> 8);
	}
	CHECK(mic_level_verdict(&l) == MIC_FAINT, "a tone shifted down 8 bits (RMS %u.%u, %u zeroes, tilt %u): %s",
	    mic_level_rms10(&l) / 10, mic_level_rms10(&l) % 10, mic_level_zero_permille(&l), mic_level_tilt_permille(&l),
	    mic_verdict_name(mic_level_verdict(&l)));
	/* a stuck low bit: 0 and 1 by turns */
	mic_level_start(&l);
	for (int i = 0; i < 48000; i++) {
		mic_level_add(&l, i & 1);
	}
	CHECK(mic_level_verdict(&l) == MIC_FAINT, "a toggling bit: %s", mic_verdict_name(mic_level_verdict(&l)));

	/* speech-like sound at -30 dB, and the same 30 dB too loud */
	mic_level_start(&l);
	for (int i = 0; i < 48000; i++) {
		mic_level_add(&l, (int32_t)lrint(1036.0 * sin(2.0 * M_PI * 220.0 * i / 48000.0) + gauss() * 2.2));
	}
	CHECK(mic_level_verdict(&l) == MIC_SOUND, "a quiet voice: %s", mic_verdict_name(mic_level_verdict(&l)));
	mic_level_start(&l);
	for (int i = 0; i < 48000; i++) {
		double s = 32768.0 * 3.0 * sin(2.0 * M_PI * 220.0 * i / 48000.0);

		mic_level_add(&l, (int32_t)(s > 32767.0 ? 32767.0 : s < -32768.0 ? -32768.0 : s));
	}
	CHECK(mic_level_verdict(&l) == MIC_CLIPS, "a clipped voice: %s", mic_verdict_name(mic_level_verdict(&l)));
	CHECK(mic_level_isqrt(0) == 0 && mic_level_isqrt(1) == 1 && mic_level_isqrt(15) == 3 && mic_level_isqrt(16) == 4 &&
	    mic_level_isqrt(0xFFFFFFFFFFFFFFFFull) == 0xFFFFFFFFull, "the square root is wrong");
}

int
main(void)
{
	test_logged();
	test_transitions();
	test_caps();
	test_top();
	test_headset();
	test_micd();
	test_level();
	if (failures != 0) {
		printf("mic_test: %d FAILED\n", failures);
		return 1;
	}
	printf("mic_test: the microphones' steps, caps and level numbers hold\n");
	return 0;
}
