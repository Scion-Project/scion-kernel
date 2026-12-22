/* SPDX-License-Identifier: MIT-0 */
/*
 * What is in the Galaxy S9's headphone jack: headphones (three contacts) or a headset with a microphone (four). The
 * CS47L93 measures the resistance between the plug's microphone contact and ground; the steps of that measurement and
 * the rule that reads it are here, plain C with no kernel headers (a codec, tools/arch-layers.conf), for
 * hakios.cs47l93.c to run over SPI and tools/mic_test.c to check on a computer.
 *
 * The facts (the S9's device tree, the codec's accessory-detect node, and Cirrus's driver for the chip's family, both
 * read for facts, nothing copied): the microphone contact is sensed on MICDET1 with MICDET2 as ground, biased from
 * MICBIAS2 (2.8 V, external capacitor, soft start) through its switch A; the measurement is the chip's ADC mode, bias
 * start time 1, rate 7, debounce on, at most 1 s; the phone's own software takes an open circuit for a microphone.
 * The ADC's value, 7 bits, is an index into the chip's table of resistances, whose last entry (64) stands for 30 kOhm and
 * the one before it (63) for 1257 Ohm: a microphone is 1258 Ohm to 30 kOhm, headphones short the contact to ground.
 * So: 64 or more, a headset; less, headphones.
 *
 * The chip clamps the microphone contact to ground while nothing is being measured (MICD_CLAMP_CONTROL's override);
 * the measurement takes the clamp's override off, and with a headset in it stays off, or its microphone would be
 * shorted. It goes back to what it was when the plug is headphones', and when the plug is pulled.
 *
 * MICBIAS2 is on for the measurement only. A capture from the headset's microphone switches it on again
 * (hakios.cs47l93_mic.h, CS47L93_MIC_HEADSET) and off at its end.
 */
#ifndef HAKIOS_CS47L93_MICD_H
#define HAKIOS_CS47L93_MICD_H

#include "hakios.cs47l93_mic.h"

#define CS47L93_MIC_BIAS_CTRL_2         0x0219  /* MICBIAS2: as MIC_BIAS_CTRL_1 */
#define CS47L93_MIC_BIAS_CTRL_6         0x021E  /* MICBIAS2's switches: A ENA 0 DISCH 1 */
#define CS47L93_MIC_DETECT_1_CONTROL_0  0x02A2  /* MICD1_GND [2:0], MICD1_SENSE [7:4], MICD1_ADC_MODE 15 */
#define CS47L93_MIC_DETECT_1_CONTROL_1  0x02A3  /* MICD_ENA 0, MICD_DBTIME 1, BIAS_SRC [7:4], RATE [11:8], STARTTIME [15:12] */
#define CS47L93_MIC_DETECT_1_CONTROL_3  0x02A5  /* MICD_STS 0, MICD_VALID 1 */
#define CS47L93_MIC_DETECT_1_CONTROL_4  0x02AB  /* MICDET_ADCVAL [6:0] */
#define CS47L93_MICD_CLAMP_CONTROL      0x02C6  /* the clamp's mode [3:0] (the jack's: left alone), MICD_CLAMP_OVD 4 */
#define CS47L93_MICD_ENA                0x0001
#define CS47L93_MICD_VALID              0x0002
#define CS47L93_MICD_CLAMP_OVD          0x0010
#define CS47L93_MICD_ADCVAL             0x007F
#define CS47L93_MICD_TIMEOUT_MS         1000    /* cirrus,micd-timeout-ms */
#define CS47L93_MICD_POLL_MS            20
#define CS47L93_MICD_HEADSET_FROM       64u     /* the ADC's value from which the contact has a microphone on it */
#define CS47L93_MICD_OPS_MAX            8

/* the measurement's reading: a headset (a microphone, or the open circuit the phone takes for one) */
static inline bool
cs47l93_micd_is_headset(uint16_t adc_register)
{
	return (adc_register & CS47L93_MICD_ADCVAL) >= CS47L93_MICD_HEADSET_FROM;
}

/* MIC_DETECT_1_CONTROL_3 as read during the measurement: it is done */
static inline bool
cs47l93_micd_done(uint16_t status)
{
	return (status & CS47L93_MICD_VALID) != 0;
}

/* the measurement started: the clamp's override off, the ADC mode on MICDET1 / MICDET2, MICBIAS2 and its switch, MICD on */
static inline unsigned
cs47l93_micd_begin_ops(struct cs47l93_op *ops, unsigned max)
{
	const struct cs47l93_mic_desc *d = cs47l93_mic_desc(CS47L93_MIC_HEADSET);
	unsigned n = 0;

	n = cs47l93_op_put(ops, n, max, (struct cs47l93_op){ CS47L93_MICD_CLAMP_CONTROL, CS47L93_MICD_CLAMP_OVD, 0,
		                                             CS47L93_MICD_CLAMP_OVD, 0, "MICD_CLAMP_CONTROL (the override off)" });
	n = cs47l93_op_put(ops, n, max, (struct cs47l93_op){ CS47L93_MIC_DETECT_1_CONTROL_0, 0x8000 | 0x00F0 | 0x0007,
		                                             0x8000 | 0u << 4 | 1u, 0x80F7, 0,
		                                             "MIC_DETECT_1_CONTROL_0 (ADC mode, sense MICDET1, ground MICDET2)" });
	n = cs47l93_op_put(ops, n, max, (struct cs47l93_op){ d->bias, d->bias_mask, d->bias_value, d->bias_mask, 0,
		                                             "MIC_BIAS_CTRL_2 (MICBIAS2: 2.8 V, external cap, soft start, on)" });
	n = cs47l93_op_put(ops, n, max, (struct cs47l93_op){ d->sw, (uint16_t)(d->sw_ena | d->sw_disch),
		                                             (uint16_t)(d->sw_ena | d->sw_disch),
		                                             (uint16_t)(d->sw_ena | d->sw_disch), 5, "MICBIAS2's switch A on" });
	n = cs47l93_op_put(ops, n, max, (struct cs47l93_op){ CS47L93_MIC_DETECT_1_CONTROL_1, 0xF000 | 0x0F00 | 0x00F0 | 0x0003,
		                                             1u << 12 | 7u << 8 | 4u << 4 | 0x0002 | CS47L93_MICD_ENA, 0xFFF3, 0,
		                                             "MIC_DETECT_1_CONTROL_1 (start 1, rate 7, bias MICBIAS2A, debounce, MICD on)" });
	return n;
}

/* before the ADC's value is read: MICD off (the chip gives the value only then) */
static inline unsigned
cs47l93_micd_read_ops(struct cs47l93_op *ops, unsigned max)
{
	return cs47l93_op_put(ops, 0, max, (struct cs47l93_op){ CS47L93_MIC_DETECT_1_CONTROL_1, CS47L93_MICD_ENA, 0,
		                                                CS47L93_MICD_ENA, 0, "MIC_DETECT_1_CONTROL_1 (MICD off)" });
}

/*
 * After the reading: MICBIAS2's switch and the regulator off, whatever was found; and unless a headset is in, the
 * clamp's override back as it was before the measurement (`ovd_was': MICD_CLAMP_CONTROL as read then).
 */
static inline unsigned
cs47l93_micd_end_ops(bool headset, uint16_t ovd_was, struct cs47l93_op *ops, unsigned max)
{
	const struct cs47l93_mic_desc *d = cs47l93_mic_desc(CS47L93_MIC_HEADSET);
	unsigned n = 0;

	n = cs47l93_op_put(ops, n, max, (struct cs47l93_op){ d->sw, d->sw_ena, 0, d->sw_ena, 0, "MICBIAS2's switch A off" });
	n = cs47l93_op_put(ops, n, max, (struct cs47l93_op){ d->bias, CS47L93_BIAS_ENA, 0, CS47L93_BIAS_ENA, 0, "MICBIAS2 off" });
	if (!headset) {
		n = cs47l93_op_put(ops, n, max, (struct cs47l93_op){ CS47L93_MICD_CLAMP_CONTROL, CS47L93_MICD_CLAMP_OVD,
			                                             (uint16_t)(ovd_was & CS47L93_MICD_CLAMP_OVD), CS47L93_MICD_CLAMP_OVD,
			                                             0, "MICD_CLAMP_CONTROL (the override as it was)" });
	}
	return n;
}

/* the plug pulled with a headset in: the clamp's override as it was */
static inline unsigned
cs47l93_micd_gone_ops(uint16_t ovd_was, struct cs47l93_op *ops, unsigned max)
{
	return cs47l93_op_put(ops, 0, max, (struct cs47l93_op){ CS47L93_MICD_CLAMP_CONTROL, CS47L93_MICD_CLAMP_OVD,
		                                                (uint16_t)(ovd_was & CS47L93_MICD_CLAMP_OVD), CS47L93_MICD_CLAMP_OVD,
		                                                0, "MICD_CLAMP_CONTROL (the override as it was)" });
}

#endif /* HAKIOS_CS47L93_MICD_H */
