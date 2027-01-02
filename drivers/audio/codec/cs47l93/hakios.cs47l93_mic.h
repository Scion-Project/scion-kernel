/* SPDX-License-Identifier: MIT-0 */
/*
 * The Galaxy S9's microphones as the CS47L93's driver switches them (drivers/audio/codec/cs47l93/hakios.cs47l93.c): which of the
 * codec's inputs each one is on, the registers that power it and take it away again, in order, and its gain with a
 * hard cap. Plain C with no kernel headers (a codec, tools/arch-layers.conf), checked on a computer by
 * tools/mic_test.c (tools/mic-test.sh) against the register values a phone has logged.
 *
 * THE MICROPHONES (the S9's device tree, the sound node's routing and the codec's cirrus,inmode / cirrus,dmic-ref;
 * mixer_paths.xml's dev-main-mic; read for facts, nothing copied):
 *   main   the bottom one: a digital microphone on IN3L, powered from MICBIAS1 through its switch A, its clock's supply
 *          MICBIAS1 (cirrus,dmic-ref's third cell, 1), 3.072 MHz, the high-pass filter on
 *   headset  a wired headset's, analogue, on IN1L's B pins with MICBIAS2 (2.8 V) through its switch A
 *          (mixer_paths.xml's dev-headset-mic); told from headphones by hakios.cs47l93_micd.h
 *   top    the second one, at the top edge (mixer_paths.xml's dev-2nd-mic): the same on IN4L and MICBIAS1's switch B.
 *          No phone has logged its registers yet: the test holds its steps against the main one's, register for register
 *
 * THE ORDER. Going on: the regulator (MICBIAS1: 1.8 V, external capacitor), the microphone's switch (active discharge
 * kept), 5 ms, the input's control, its clock, its volume (IN_VU written with it, which reads back 0), the input's
 * enable, 20 ms. Going off: the input's enable, the switch, and the regulator once no microphone that is to stay on
 * hangs from it. cs47l93_mics_ops() makes the steps from "these are on" to "these are wanted"; with none wanted every
 * MICBIAS is off at its end, whatever was on (the rule: a microphone has power only while something records).
 * MICVDD itself (LDO2 at 3.0 V with its charge pump) is made once at boot and stays: nothing hangs from it then.
 *
 * Logged on a phone (iOS 27, 9 November, the boot's step 5), each register before and after:
 *   0218 00e6 -> 8065   021c 2222 -> 2223   0320 0000 -> 8800   0322 0500 -> 0500   0321 0090 -> 0090   0300 0000 -> 0020
 * and the test holds the steps made here against exactly these.
 *
 * THE GAIN. A digital microphone has no amplifier in the codec: its level is the input's digital volume
 * (ADC_DIGITAL_VOLUME_nL [7:0]: 0x80 is 0 dB, 0.5 dB a step). The main microphone starts at CS47L93_MIC_VOL_DEFAULT
 * (+8 dB, what it was verified with) and cs47l93_mic_vol= cannot take it above CS47L93_MIC_VOL_MAX (+13 dB, the top of
 * what Android's main-microphone paths use on this phone, 129 to 154): a larger value is refused and the default
 * stays, and the steps made here never carry more, whatever they are given.
 */
#ifndef HAKIOS_CS47L93_MIC_H
#define HAKIOS_CS47L93_MIC_H

#include <stdbool.h>
#include <stdint.h>

/* the microphones; a set of them is a mask of 1 << these */
enum cs47l93_mic {
	CS47L93_MIC_NONE = 0,
	CS47L93_MIC_MAIN = 1,           /* the bottom one: DMIC1 on IN3L, MICBIAS1's switch A */
	CS47L93_MIC_TOP = 2,            /* the second one, at the top edge: DMIC4 on IN4L, MICBIAS1's switch B */
	CS47L93_MIC_HEADSET = 3,        /* a wired headset's: analogue, on IN1L's B pins, MICBIAS2's switch A */
	CS47L93_MIC_COUNT
};
#define CS47L93_MIC_BIT(m)              (1u << (m))

#define CS47L93_MIC_VOL_0DB             0x80u   /* an input's digital volume: 0 dB, 0.5 dB a step */
#define CS47L93_MIC_VOL_DEFAULT         0x90u   /* +8 dB */
#define CS47L93_MIC_VOL_MAX             0x9Au   /* +13 dB: the hard cap */
#define CS47L93_MIC_TOP_VOL_DEFAULT     0x8Fu   /* +7.5 dB: what the phone's Android configuration gives the top one */
/* the headset's microphone is analogue: its gain is IN1L's amplifier, 0 to 31 dB in the register as 0x40 + dB */
#define CS47L93_HEADSET_PGA_DB          12u     /* (Android's paths use 20 and 31) */
#define CS47L93_HEADSET_PGA_DB_MAX      20u     /* the hard cap */
#define CS47L93_HEADSET_PGA(db)         ((uint16_t)((0x40u + ((db) > CS47L93_HEADSET_PGA_DB_MAX ? CS47L93_HEADSET_PGA_DB_MAX : (db))) << 1))

/* the codec's registers the microphones use (madera/registers.h); nothing else is ever in a step made here */
#define CS47L93_MIC_CHARGE_PUMP_1       0x0200  /* CPMIC_ENA 0, CPMIC_BYPASS 1 */
#define CS47L93_LDO2_CONTROL_1          0x0213  /* LDO2_VSEL [10:5] */
#define CS47L93_MIC_BIAS_CTRL_1         0x0218  /* MICBIAS1: ENA 0, BYPASS 1, DISCH 2, RATE 3, LVL [8:5], EXT_CAP 15 */
#define CS47L93_MIC_BIAS_CTRL_5         0x021C  /* MICBIAS1's switches: A ENA 0 DISCH 1, B 4 5, C 8 9 */
#define CS47L93_INPUT_ENABLES           0x0300  /* IN1L 1, IN3L 5, IN4L 7 */
#define CS47L93_IN1L_CONTROL            0x0310  /* HPF 15, IN1L_SRC 14 (1: the B pins), SRC_SE 13, IN1_MODE 10 (0: analogue), PGA_VOL [7:1] */
#define CS47L93_ADC_DIGITAL_VOLUME_1L   0x0311
#define CS47L93_IN3L_CONTROL            0x0320  /* HPF 15, IN3_DMIC_SUP [12:11] */
#define CS47L93_ADC_DIGITAL_VOLUME_3L   0x0321  /* IN_VU 9, MUTE 8, DIG_VOL [7:0] */
#define CS47L93_DMIC3L_CONTROL          0x0322  /* IN3_OSR [10:8]: 5 is 3.072 MHz */
#define CS47L93_IN4L_CONTROL            0x0328  /* as IN3L's */
#define CS47L93_ADC_DIGITAL_VOLUME_4L   0x0329
#define CS47L93_DMIC4L_CONTROL          0x032A
#define CS47L93_AIF1TX1MIX_SOURCE       0x0700  /* AIF1TXn's first input at + 8 (n - 1); its volume at + 1 */
#define CS47L93_IN_VU                   0x0200
#define CS47L93_MIX_0DB                 0x0080  /* a mixer input's volume [7:1]: 0x40 */
#define CS47L93_BIAS_ENA                0x0001
#define CS47L93_SLOTS                   2       /* AIF1TX1 and AIF1TX2: the left and right slots of UAIF0 */

/* one step: (register & ~mask) | value, read back and held against `verify', then `wait_ms' */
struct cs47l93_op {
	uint16_t reg, mask, value, verify, wait_ms;
	const char *what;
};
#define CS47L93_MIC_OPS_MAX             32

struct cs47l93_mic_gains {
	uint32_t main_vol;              /* IN3L's digital volume (cs47l93_mic_vol) */
	uint32_t top_vol;               /* IN4L's */
};

/* cs47l93_mic_vol=V: taken only up to the cap; true when V is used */
static inline bool
cs47l93_mic_vol_ok(uint32_t v)
{
	return v <= CS47L93_MIC_VOL_MAX;
}

/* a digital volume in tenths of a dB (for the log): 0x90 -> 80 */
static inline int
cs47l93_mic_vol_tenths_db(uint32_t v)
{
	return ((int)v - (int)CS47L93_MIC_VOL_0DB) * 5;
}

/* a microphone's place on the codec */
struct cs47l93_mic_desc {
	const char *name;
	uint16_t ena;                           /* its bit of INPUT_ENABLES */
	uint16_t ctrl, ctrl_mask, ctrl_value;   /* INnL_CONTROL */
	uint16_t dmic, dmic_mask, dmic_value;   /* DMICnL_CONTROL (0: an analogue input, no clock) */
	uint16_t vol;                           /* ADC_DIGITAL_VOLUME_nL */
	uint16_t bias, bias_mask, bias_value;   /* its regulator's register, and what switches it on */
	uint16_t sw, sw_ena, sw_disch;          /* the regulator's switch to this microphone */
	uint8_t source;                         /* what a mixer calls the input (madera_mixer_values) */
};

static inline const struct cs47l93_mic_desc *
cs47l93_mic_desc(unsigned mic)
{
	static const struct cs47l93_mic_desc table[CS47L93_MIC_COUNT] = {
		[CS47L93_MIC_MAIN] = {
			.name = "the main microphone (IN3L)", .ena = 0x0020,
			.ctrl = CS47L93_IN3L_CONTROL, .ctrl_mask = 0x8000 | 0x1800, .ctrl_value = 0x8000 | 1u << 11,
			.dmic = CS47L93_DMIC3L_CONTROL, .dmic_mask = 0x0700, .dmic_value = 5u << 8,
			.vol = CS47L93_ADC_DIGITAL_VOLUME_3L,
			.bias = CS47L93_MIC_BIAS_CTRL_1, .bias_mask = 0x8000 | 0x01E0 | 0x000B, .bias_value = 0x8000 | 3u << 5 | 0x0001,
			.sw = CS47L93_MIC_BIAS_CTRL_5, .sw_ena = 0x0001, .sw_disch = 0x0002, .source = 0x14,
		},
		/* the same kind of microphone on the same regulator (its clock supply too: the device tree's dmic-ref) */
		[CS47L93_MIC_TOP] = {
			.name = "the top microphone (IN4L)", .ena = 0x0080,
			.ctrl = CS47L93_IN4L_CONTROL, .ctrl_mask = 0x8000 | 0x1800, .ctrl_value = 0x8000 | 1u << 11,
			.dmic = CS47L93_DMIC4L_CONTROL, .dmic_mask = 0x0700, .dmic_value = 5u << 8,
			.vol = CS47L93_ADC_DIGITAL_VOLUME_4L,
			.bias = CS47L93_MIC_BIAS_CTRL_1, .bias_mask = 0x8000 | 0x01E0 | 0x000B, .bias_value = 0x8000 | 3u << 5 | 0x0001,
			.sw = CS47L93_MIC_BIAS_CTRL_5, .sw_ena = 0x0010, .sw_disch = 0x0020, .source = 0x16,
		},
		/*
		 * analogue and differential on IN1L's B pins (the device tree's cirrus,inmode, Android's "IN1L Mux" B), with
		 * the high-pass filter; MICBIAS2 at 2.8 V with an external capacitor and a soft start, through its switch A
		 */
		[CS47L93_MIC_HEADSET] = {
			.name = "the headset's microphone (IN1L, B)", .ena = 0x0002,
			.ctrl = CS47L93_IN1L_CONTROL, .ctrl_mask = 0x8000 | 0x4000 | 0x2000 | 0x0400 | 0x00FE,
			.ctrl_value = 0x8000 | 0x4000 | CS47L93_HEADSET_PGA(CS47L93_HEADSET_PGA_DB),
			.vol = CS47L93_ADC_DIGITAL_VOLUME_1L,
			.bias = 0x0219, .bias_mask = 0x8000 | 0x01E0 | 0x000B, .bias_value = 0x8000 | 13u << 5 | 0x0008 | 0x0001,
			.sw = 0x021E, .sw_ena = 0x0001, .sw_disch = 0x0002, .source = 0x10,
		},
	};

	return mic > CS47L93_MIC_NONE && mic < CS47L93_MIC_COUNT ? &table[mic] : (const struct cs47l93_mic_desc *)0;
}

/* a microphone's digital volume as it goes into a step: never above the cap */
static inline uint16_t
cs47l93_mic_vol_of(unsigned mic, const struct cs47l93_mic_gains *g)
{
	uint32_t v = mic == CS47L93_MIC_MAIN ? g->main_vol : mic == CS47L93_MIC_TOP ? g->top_vol : CS47L93_MIC_VOL_0DB;

	return (uint16_t)(v > CS47L93_MIC_VOL_MAX ? CS47L93_MIC_VOL_MAX : v);
}

/* a set of microphones uses the regulator at `bias' */
static inline bool
cs47l93_mics_use_bias(uint32_t mics, uint16_t bias)
{
	for (unsigned m = CS47L93_MIC_NONE + 1; m < CS47L93_MIC_COUNT; m++) {
		if ((mics & CS47L93_MIC_BIT(m)) && cs47l93_mic_desc(m)->bias == bias) {
			return true;
		}
	}
	return false;
}

static inline unsigned
cs47l93_op_put(struct cs47l93_op *ops, unsigned n, unsigned max, struct cs47l93_op op)
{
	if (n < max) {
		ops[n] = op;
	}
	return n + 1;
}

/* MICVDD, the supply every MICBIAS is made from: LDO2 at 3.0 V with the microphones' charge pump; then 3 ms */
static inline unsigned
cs47l93_micvdd_ops(struct cs47l93_op *ops, unsigned max)
{
	unsigned n = 0;

	n = cs47l93_op_put(ops, n, max, (struct cs47l93_op){ CS47L93_LDO2_CONTROL_1, 0x07E0, 0x24 << 5, 0x07E0, 0,
		                                             "LDO2_CONTROL_1 (MICVDD 3.0 V)" });
	n = cs47l93_op_put(ops, n, max, (struct cs47l93_op){ CS47L93_MIC_CHARGE_PUMP_1, 0x0003, 0x0001, 0x0003, 3,
		                                             "MIC_CHARGE_PUMP_1 (CPMIC_ENA, no bypass)" });
	return n;
}

/*
 * The steps from the microphones in `have' being on to those in `want' (masks of CS47L93_MIC_BIT()): what is not
 * wanted off first, then what is wanted and not on. Returns how many steps there are; more than `max' means none of
 * them may be used (never with CS47L93_MIC_OPS_MAX).
 */
static inline unsigned
cs47l93_mics_ops(uint32_t have, uint32_t want, const struct cs47l93_mic_gains *g, struct cs47l93_op *ops, unsigned max)
{
	unsigned n = 0;

	for (unsigned m = CS47L93_MIC_NONE + 1; m < CS47L93_MIC_COUNT; m++) {
		const struct cs47l93_mic_desc *d = cs47l93_mic_desc(m);

		if (!(have & ~want & CS47L93_MIC_BIT(m))) {
			continue;
		}
		n = cs47l93_op_put(ops, n, max, (struct cs47l93_op){ CS47L93_INPUT_ENABLES, d->ena, 0, d->ena, 0,
			                                             "INPUT_ENABLES (the input off)" });
		n = cs47l93_op_put(ops, n, max, (struct cs47l93_op){ d->sw, d->sw_ena, 0, d->sw_ena, 0,
			                                             "the MICBIAS switch off (discharged)" });
	}
	for (unsigned m = CS47L93_MIC_NONE + 1; m < CS47L93_MIC_COUNT; m++) {
		const struct cs47l93_mic_desc *d = cs47l93_mic_desc(m);
		bool first = true;

		for (unsigned k = CS47L93_MIC_NONE + 1; k < m; k++) {
			first = first && cs47l93_mic_desc(k)->bias != d->bias;  /* each regulator once */
		}
		if (first && cs47l93_mics_use_bias(have, d->bias) && !cs47l93_mics_use_bias(want, d->bias)) {
			n = cs47l93_op_put(ops, n, max, (struct cs47l93_op){ d->bias, CS47L93_BIAS_ENA, 0, CS47L93_BIAS_ENA, 0,
				                                             "the MICBIAS regulator off" });
		}
		if (first && cs47l93_mics_use_bias(want, d->bias) && !cs47l93_mics_use_bias(have, d->bias)) {
			n = cs47l93_op_put(ops, n, max, (struct cs47l93_op){ d->bias, d->bias_mask, d->bias_value, d->bias_mask, 0,
				                                             "the MICBIAS regulator (external cap, on)" });
		}
	}
	for (unsigned m = CS47L93_MIC_NONE + 1; m < CS47L93_MIC_COUNT; m++) {
		const struct cs47l93_mic_desc *d = cs47l93_mic_desc(m);
		uint16_t vol = cs47l93_mic_vol_of(m, g);

		if (!(want & ~have & CS47L93_MIC_BIT(m))) {
			continue;
		}
		n = cs47l93_op_put(ops, n, max, (struct cs47l93_op){ d->sw, (uint16_t)(d->sw_ena | d->sw_disch),
			                                             (uint16_t)(d->sw_ena | d->sw_disch),
			                                             (uint16_t)(d->sw_ena | d->sw_disch), 5,
			                                             "the MICBIAS switch on (active discharge)" });
		n = cs47l93_op_put(ops, n, max, (struct cs47l93_op){ d->ctrl, d->ctrl_mask, d->ctrl_value, d->ctrl_mask, 0,
			                                             "the input's control" });
		if (d->dmic != 0) {
			n = cs47l93_op_put(ops, n, max, (struct cs47l93_op){ d->dmic, d->dmic_mask, d->dmic_value, d->dmic_mask, 0,
				                                             "the digital microphone's clock" });
		}
		n = cs47l93_op_put(ops, n, max, (struct cs47l93_op){ d->vol, 0x03FF, (uint16_t)(CS47L93_IN_VU | vol), 0x01FF, 0,
			                                             "the input's digital volume (unmuted; IN_VU taken)" });
		n = cs47l93_op_put(ops, n, max, (struct cs47l93_op){ CS47L93_INPUT_ENABLES, d->ena, d->ena, d->ena, 20,
			                                             "INPUT_ENABLES (the input on)" });
	}
	return n;
}

/* what AIF1TX(slot + 1) sends: a microphone (or nothing), at 0 dB */
static inline unsigned
cs47l93_slot_ops(unsigned slot, unsigned mic, struct cs47l93_op *ops, unsigned max)
{
	const struct cs47l93_mic_desc *d = cs47l93_mic_desc(mic);
	uint16_t reg = (uint16_t)(CS47L93_AIF1TX1MIX_SOURCE + 8 * (slot % CS47L93_SLOTS));
	unsigned n = 0;

	n = cs47l93_op_put(ops, n, max, (struct cs47l93_op){ reg, 0x00FF, d != 0 ? d->source : 0, 0x00FF, 0,
		                                             "AIF1TXnMIX source 1" });
	n = cs47l93_op_put(ops, n, max, (struct cs47l93_op){ (uint16_t)(reg + 1), 0x00FE, CS47L93_MIX_0DB, 0x00FE, 0,
		                                             "AIF1TXnMIX volume 1 (0 dB)" });
	return n;
}

/* the two slots of a capture as one word (0: nothing records), and back */
static inline uint32_t
cs47l93_capture_word(unsigned slot0, unsigned slot1)
{
	return 0x10000u | (slot1 & 0xFFu) << 8 | (slot0 & 0xFFu);
}

static inline unsigned
cs47l93_capture_slot(uint32_t word, unsigned slot)
{
	unsigned mic = word >> (8 * (slot % CS47L93_SLOTS)) & 0xFFu;

	return word != 0 && mic < CS47L93_MIC_COUNT ? mic : CS47L93_MIC_NONE;
}

/* the microphones a capture needs on */
static inline uint32_t
cs47l93_capture_mics(uint32_t word)
{
	uint32_t mics = 0;

	for (unsigned slot = 0; slot < CS47L93_SLOTS; slot++) {
		unsigned mic = cs47l93_capture_slot(word, slot);

		mics |= mic != CS47L93_MIC_NONE ? CS47L93_MIC_BIT(mic) : 0;
	}
	return mics;
}

#ifdef KERNEL
/*
 * For the driver that records (hakios.exynos_abox.c): what the capture that starts now carries on UAIF0's two slots
 * (cs47l93_capture_word()), or 0 when it ends. Never waits: the codec's own thread does the switching.
 */
void hakios_cs47l93_capture(uint32_t word);
void hakios_cs47l93_mic_call(bool muted, bool loud);    /* the main microphone in a call; loud: the loudspeaker plays beside it */
#endif

#endif /* HAKIOS_CS47L93_MIC_H */
