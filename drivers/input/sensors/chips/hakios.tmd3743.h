/* SPDX-License-Identifier: MIT-0 */
/*
 * ams OSRAM's TMD3743: light and proximity, under the display. The two take turns, a light measurement (25 ms), then a proximity one,
 * as they do in Android: the proximity's infrared light would be in the other's result. Only what is wanted runs, so the
 * infrared light is off unless somebody asks for proximity.
 *
 * Light: five counts, clear, red, green, blue and wide, each with a small correction beside it. Lux is a weighted sum of them, or, for light whose
 * share of green is not that of a lamp or the sun, the wide count alone. The gain, the same for all five, follows the light: down when
 * a count is full, up when the fullest is below a quarter.
 * THE DISPLAY'S OWN LIGHT IS IN IT. The sensor looks through the picture. In step with the display a measurement falls into the dark part of its
 * pulses, and what is left is below one lux up to a middle brightness; by itself it sees the lit part too, and how much that is, is
 * a question for the phone (docs/pixel10-sensors.md, "Light").
 *
 * Proximity: how much of the chip's infrared light comes back, less what the display itself sends back (the baseline). Near from
 * 1500, far again from 900. The baseline is a typical one; when the readings stay below it, the phone's own is lower
 * and theirs is taken. (Android also measures it upwards, and calls everything far in strong infrared light; its limits are not known.)
 *
 * The chip can run in step with the display's picture, 60 a second (its own wire), or by itself. By itself is the default: whether
 * the wire works while no Android set it up is a question for the phone.
 *
 * Sources, facts only. There is no public data sheet of this part. Registers, set-up, results, formulas and numbers: read
 * from the phone's own sensor firmware and settings by a separate reader (docs/pixel10-sensors.md). ams's public data sheet of the
 * TMD3719, an older part of the family, has the trigger register with the same fields (5 "with the display", 0 "off").
 */
#ifndef _HAKIOS_TMD3743_H_
#define _HAKIOS_TMD3743_H_

#include "hakios.sensor_chip.h"

#define TMD3743_ADDR            0x39
#define TMD3743_REG_LIGHT_FIX   0x02            /* 5 bytes: the corrections of wide, blue, green, red, clear */
#define TMD3743_REG_PROX_FIX    0x07
#define TMD3743_REG_INTERRUPTS  0x31
#define  TMD3743_LIGHT_READY    0x08            /* the same bits in both */
#define  TMD3743_PROX_READY     0x10
#define TMD3743_REG_CLOCK_TRIM  0x40            /* 0: the oscillator as it is. 2: trimmed on the display's pulses */
#define TMD3743_REG_FAKE_VSYNC  0x41
#define TMD3743_REG_PERIOD      0x43            /* 3 bytes, ticks from one picture to the next, less one */
#define TMD3743_REG_LIGHT_DELAY 0x49            /* 3 bytes, ticks from the picture's start */
#define TMD3743_REG_PROX_DELAY  0x4c            /* 3 bytes, the same */
#define TMD3743_REG_VSYNC_LOST  0x54            /* 3 bytes, ticks */
#define TMD3743_REG_PROX_GAIN2  0x60
#define TMD3743_REG_VSYNC_65    0x65            /* what it means is not known */
#define TMD3743_REG_PROX_PULSES 0x6e            /* less one */
#define TMD3743_REG_PROX_PULSE  0x76            /* how long one is */
#define TMD3743_REG_ENABLE      0x80
#define  TMD3743_ON             0x01
#define  TMD3743_LIGHT_ON       0x02
#define  TMD3743_PROX_ON        0x04
#define TMD3743_REG_SAMPLE_TIME 0x83            /* 2 bytes, ticks less one */
#define TMD3743_REG_TRIGGER     0x87            /* 6:4 proximity, 2:0 light: 0 one after the other, 5 with the display */
#define TMD3743_REG_LIMITS      0x8a            /* low and high, 3 bytes each */
#define TMD3743_REG_ID          0x92
#define TMD3743_ID              0x95
#define TMD3743_REG_SAMPLES     0x9d            /* 2 bytes, less one */
#define TMD3743_REG_RESIDUALS   0xac
#define TMD3743_REG_SEQUENCE    0xad
#define  TMD3743_LIGHT_SEQUENCE 0x70
#define  TMD3743_PROX_SEQUENCE  0x30
#define TMD3743_REG_PROX_B4     0xb4            /* 7:5 are 3; the low bits are the factory's trim and stay */
#define TMD3743_REG_VSYNC       0xbe
#define TMD3743_REG_GAINS       0xd0            /* 3 bytes of two gains: clear and red, green and blue, wide and proximity */
#define TMD3743_REG_DIODES      0xd3            /* 5 bytes: which diodes make which count */
#define TMD3743_REG_DD          0xdd
#define TMD3743_REG_STATUS      0xe6
#define TMD3743_REG_PROX_DATA   0xfb            /* one burst, 8 bytes: the count, the infrared light around, one unused */
#define TMD3743_PROX_BYTES      8
#define TMD3743_REG_LIGHT_DATA  0xfd            /* one burst, 15 bytes. Another place than 0xfb's third byte */
#define TMD3743_CHANNELS        5
#define TMD3743_TICKS(us)       ((us) * 18 / 25)        /* one is 1388.889 ns */
#define TMD3743_PICTURE_TICKS   12000                   /* 60 a second */
#define TMD3743_GAIN_TOP        7               /* gains are powers of two */
#define TMD3743_GAIN_FIRST      4
#define TMD3743_PROX_GAIN       7               /* 128 */
#define TMD3743_PROX_BASE       6102
#define TMD3743_PROX_NEAR       1500
#define TMD3743_PROX_FAR        900
#define TMD3743_BELOW_BASE      8               /* readings below the baseline until it moves */
#define TMD3743_NO_RESULT       25              /* reads with nothing new: over a second at the driver's usual 50 ms */
#define TMD3743_LUX_MOST        200000
#define TMD3743_WIDE_WEIGHT     30000000                /* lux from the wide count alone, in millionths */

/* how long the light is measured, and when after the picture's start */
struct tmd3743_time {
	uint32_t sample_us, samples, light_delay_us, prox_delay_us;
};
/* by itself: six of the display's 240 pulses a second, whatever their beginning */
static const struct tmd3743_time tmd3743_alone = { 5000, 5, 0, 0 };
/* in step: one sample between two pulses; good up to a brightness of 791 of 4095, above which the dark part is shorter */
static const struct tmd3743_time tmd3743_in_step = { 1600, 1, 3266, 13800 };

enum tmd3743_turn { TMD3743_LIGHT, TMD3743_PROX };

struct tmd3743 {
	bool with_display;                      /* set by the driver before the start: measure in step with the display */
	uint32_t types;
	enum tmd3743_turn turn;                 /* what is being measured now */
	uint8_t gain;
	bool near;
	int32_t base, below_sum;
	uint32_t below, nothing;
};

struct tmd3743_write { uint8_t reg, value; };

static inline const char *
tmd3743_write_all(const struct sensor_bus *bus, const struct tmd3743_write *w, size_t n)
{
	const char *why = NULL;
	for (size_t i = 0; why == NULL && i < n; i++) {
		why = sensor_write_reg(bus, TMD3743_ADDR, w[i].reg, w[i].value);
	}
	return why;
}
#define TMD3743_WRITE_ALL(bus, list) tmd3743_write_all(bus, list, sizeof(list) / sizeof((list)[0]))
#define TMD3743_BYTE(v, n)      ((uint8_t)((uint32_t)(v) >> 8 * (n)))
#define TMD3743_THREE(reg, v)   { reg, TMD3743_BYTE(v, 0) }, { (reg) + 1, TMD3743_BYTE(v, 1) }, { (reg) + 2, TMD3743_BYTE(v, 2) }

static inline const struct tmd3743_time *
tmd3743_times(const struct tmd3743 *s)
{
	return s->with_display ? &tmd3743_in_step : &tmd3743_alone;
}

/* what both need: on, and by what it is triggered */
static inline const char *
tmd3743_wake(const struct sensor_bus *bus, bool with_display)
{
	const struct tmd3743_write alone[] = {
		{ TMD3743_REG_ENABLE, TMD3743_ON },
		{ TMD3743_REG_TRIGGER, 0 }, { TMD3743_REG_VSYNC, 0 }, { TMD3743_REG_FAKE_VSYNC, 0 }, { TMD3743_REG_CLOCK_TRIM, 0 },
	};
	const struct tmd3743_write display[] = {
		{ TMD3743_REG_ENABLE, TMD3743_ON },
		{ TMD3743_REG_TRIGGER, 0x55 }, { TMD3743_REG_VSYNC, 0x40 }, { TMD3743_REG_FAKE_VSYNC, 0 },
		TMD3743_THREE(TMD3743_REG_VSYNC_LOST, 0x0bac46),        /* 1.06 s */
		{ TMD3743_REG_CLOCK_TRIM, 2 }, { TMD3743_REG_VSYNC_65, 0x11 },
		TMD3743_THREE(TMD3743_REG_PERIOD, TMD3743_PICTURE_TICKS - 1),
	};
	const struct tmd3743_write both[] = {
		{ TMD3743_REG_STATUS, 0 },
		{ TMD3743_REG_INTERRUPTS, TMD3743_LIGHT_READY | TMD3743_PROX_READY },
	};
	const char *why = with_display ? TMD3743_WRITE_ALL(bus, display) : TMD3743_WRITE_ALL(bus, alone);
	return why != NULL ? why : TMD3743_WRITE_ALL(bus, both);
}

static inline const char *
tmd3743_set_up_light(const struct sensor_bus *bus, const struct tmd3743_time *time)
{
	const struct tmd3743_write list[] = {
		{ TMD3743_REG_DD, 0 },
		{ TMD3743_REG_DIODES, 0x8d }, { TMD3743_REG_DIODES + 1, 0x34 }, { TMD3743_REG_DIODES + 2, 0xda },
		{ TMD3743_REG_DIODES + 3, 0xb6 }, { TMD3743_REG_DIODES + 4, 0x0d },
		/* a low limit above the high one: every result counts as news */
		TMD3743_THREE(TMD3743_REG_LIMITS, 0xffffff), TMD3743_THREE(TMD3743_REG_LIMITS + 3, 0),
		{ TMD3743_REG_SAMPLE_TIME, TMD3743_BYTE(TMD3743_TICKS(time->sample_us) - 1, 0) },
		{ TMD3743_REG_SAMPLE_TIME + 1, TMD3743_BYTE(TMD3743_TICKS(time->sample_us) - 1, 1) },
		{ TMD3743_REG_SAMPLES, (uint8_t)(time->samples - 1) }, { TMD3743_REG_SAMPLES + 1, 0 },
		TMD3743_THREE(TMD3743_REG_LIGHT_DELAY, TMD3743_TICKS(time->light_delay_us)),
	};
	const char *why = TMD3743_WRITE_ALL(bus, list);
	return why != NULL ? why : sensor_set_bits(bus, TMD3743_ADDR, TMD3743_REG_RESIDUALS, 0x0f, 0);
}

static inline const char *
tmd3743_set_up_prox(const struct sensor_bus *bus, const struct tmd3743_time *time)
{
	const struct tmd3743_write list[] = {
		{ TMD3743_REG_PROX_GAIN2, 0 },          /* 1 */
		{ TMD3743_REG_PROX_PULSES, 2 - 1 },
		{ TMD3743_REG_PROX_PULSE, 0x17 },       /* 32 us */
		TMD3743_THREE(TMD3743_REG_PROX_DELAY, TMD3743_TICKS(time->prox_delay_us)),
	};
	const char *why = sensor_set_bits(bus, TMD3743_ADDR, TMD3743_REG_PROX_B4, 0xe0, 0x60);
	return why != NULL ? why : TMD3743_WRITE_ALL(bus, list);
}

/* the next measurement: whatever runs is stopped first */
static inline const char *
tmd3743_begin(const struct sensor_bus *bus, struct tmd3743 *s, enum tmd3743_turn turn)
{
	const uint8_t g = s->gain;
	const struct tmd3743_write list[] = {
		{ TMD3743_REG_ENABLE, TMD3743_ON },
		{ TMD3743_REG_GAINS, (uint8_t)(g << 4 | g) }, { TMD3743_REG_GAINS + 1, (uint8_t)(g << 4 | g) },
		{ TMD3743_REG_GAINS + 2, (uint8_t)(TMD3743_PROX_GAIN << 4 | g) },
		{ TMD3743_REG_SEQUENCE, turn == TMD3743_LIGHT ? TMD3743_LIGHT_SEQUENCE : TMD3743_PROX_SEQUENCE },
		{ TMD3743_REG_ENABLE, TMD3743_ON | (turn == TMD3743_LIGHT ? TMD3743_LIGHT_ON : TMD3743_PROX_ON) },
	};
	s->turn = turn;
	s->nothing = 0;
	return TMD3743_WRITE_ALL(bus, list);
}

static inline const char *
tmd3743_start(const struct sensor_bus *bus, void *state, uint32_t types)
{
	struct tmd3743 *s = state;
	const bool with_display = s->with_display;

	*s = (struct tmd3743){ .with_display = with_display, .types = types, .gain = TMD3743_GAIN_FIRST, .base = TMD3743_PROX_BASE };
	const char *why = tmd3743_wake(bus, with_display);
	if (why == NULL) {
		why = tmd3743_set_up_light(bus, tmd3743_times(s));
	}
	if (why == NULL) {
		why = tmd3743_set_up_prox(bus, tmd3743_times(s));
	}
	if (why == NULL) {
		why = tmd3743_begin(bus, s, types & SENSOR_BIT(HAKIOS_SENSOR_LIGHT) ? TMD3743_LIGHT : TMD3743_PROX);
	}
	return why;
}

static inline const char *
tmd3743_stop(const struct sensor_bus *bus, void *state)
{
	((struct tmd3743 *)state)->types = 0;
	return sensor_write_reg(bus, TMD3743_ADDR, TMD3743_REG_ENABLE, 0);
}

/* the counts in the order clear, red, green, blue, wide, corrected; the fullest as the chip counted it in *top */
static inline void
tmd3743_counts(const uint8_t b[3 * TMD3743_CHANNELS], const uint8_t fix[TMD3743_CHANNELS], uint32_t count[TMD3743_CHANNELS], uint32_t *top)
{
	*top = 0;
	for (int i = 0; i < TMD3743_CHANNELS; i++) {
		const uint32_t raw = b[3 * i] | (uint32_t)b[3 * i + 1] << 8 | (uint32_t)b[3 * i + 2] << 16;
		const int v = (int8_t)fix[TMD3743_CHANNELS - 1 - i] >> 2;       /* two hundredths each: -32 to 31 */
		*top = raw > *top ? raw : *top;
		count[i] = (uint32_t)((uint64_t)raw * 50 / (uint32_t)(50 - v));
	}
}

/*
 * Lux from the counts, two ways: 1.156 times a weighted sum of the five, or the wide one alone. Clear over green says which: between 2.8 and 4.8,
 * as in daylight and lamplight, the sum; below 2.4 and above 5.2 the wide one; between those limits some of each. The weights are
 * millionths, for a count per microsecond at a gain of 128. No sum here passes 2^62 with every count at its most
 */
static inline int32_t
tmd3743_lux(const uint32_t count[TMD3743_CHANNELS], uint8_t gain, uint32_t total_us)
{
	static const int32_t weight[TMD3743_CHANNELS] = { -27257599, 26672212, 124899590, 132850, -1952329 };
	const uint64_t clear = (uint64_t)count[0] * 100, green = count[2];
	int64_t sum = 0, share;                         /* the sum's, in fortieths */

	for (int i = 0; i < TMD3743_CHANNELS; i++) {
		sum += (int64_t)weight[i] * count[i];
	}
	sum = sum * (128 >> gain) / total_us / 1000 * 1156;
	const int64_t wide = (int64_t)TMD3743_WIDE_WEIGHT * count[4] * (128 >> gain) / total_us;
	if (green == 0 || clear < 240 * green || clear > 520 * green) {
		share = 0;
	} else if (clear < 280 * green) {
		share = (int64_t)(clear / green) - 240;
	} else {
		share = clear > 480 * green ? 520 - (int64_t)(clear / green) : 40;
	}
	const int64_t lux = (sum / 40 * share + wide / 40 * (40 - share)) / 1000000;
	return (int32_t)(lux < 0 ? 0 : lux > TMD3743_LUX_MOST ? TMD3743_LUX_MOST : lux);
}

static inline const char *
tmd3743_read_light(const struct sensor_bus *bus, struct tmd3743 *s, struct hakios_sensor_sample *out, unsigned *n)
{
	uint8_t b[3 * TMD3743_CHANNELS], fix[TMD3743_CHANNELS];
	uint32_t count[TMD3743_CHANNELS], top;
	const struct tmd3743_time *time = tmd3743_times(s);
	const uint32_t full = time->samples * (535 * time->sample_us + 372);

	const char *why = sensor_read_regs(bus, TMD3743_ADDR, TMD3743_REG_LIGHT_DATA, b, sizeof(b));
	if (why == NULL) {
		why = sensor_read_regs(bus, TMD3743_ADDR, TMD3743_REG_LIGHT_FIX, fix, sizeof(fix));
	}
	if (why != NULL) {
		return why;
	}
	tmd3743_counts(b, fix, count, &top);
	if (top >= full && s->gain > 0) {
		s->gain--;                              /* full: this result says nothing */
		return NULL;
	}
	out[(*n)++] = (struct hakios_sensor_sample){ .type = HAKIOS_SENSOR_LIGHT, .v = { tmd3743_lux(count, s->gain, time->samples * time->sample_us) } };
	if (top < full / 4 && s->gain < TMD3743_GAIN_TOP) {
		s->gain++;
	}
	return NULL;
}

/* near or not, from what comes back: 3.365 times the count, less the baseline */
static inline int32_t
tmd3743_near(struct tmd3743 *s, uint32_t count)
{
	const int32_t back = (int32_t)((uint64_t)count * 3365 / 1000);

	if (back < s->base) {
		s->below_sum += back;
		if (++s->below == TMD3743_BELOW_BASE) {
			s->base = s->below_sum / TMD3743_BELOW_BASE;
			s->below = 0;
			s->below_sum = 0;
		}
	} else {
		s->below = 0;
		s->below_sum = 0;
	}
	const int32_t value = back > s->base ? back - s->base : 0;
	s->near = value >= TMD3743_PROX_NEAR || (s->near && value > TMD3743_PROX_FAR);
	return value;
}

static inline const char *
tmd3743_read_prox(const struct sensor_bus *bus, struct tmd3743 *s, struct hakios_sensor_sample *out, unsigned *n)
{
	uint8_t b[TMD3743_PROX_BYTES], fix = 0;

	const char *why = sensor_read_regs(bus, TMD3743_ADDR, TMD3743_REG_PROX_DATA, b, sizeof(b));
	if (why == NULL) {
		why = sensor_read_regs(bus, TMD3743_ADDR, TMD3743_REG_PROX_FIX, &fix, 1);
	}
	if (why != NULL) {
		return why;
	}
	const uint32_t raw = b[0] | (uint32_t)b[1] << 8;
	const int v = (int8_t)fix >> 1;                 /* hundredths: -64 to 63 */
	const int32_t value = tmd3743_near(s, raw * 100 / (uint32_t)(100 - v));
	out[(*n)++] = (struct hakios_sensor_sample){ .type = HAKIOS_SENSOR_PROXIMITY, .v = { s->near, value } };
	return NULL;
}

static inline const char *
tmd3743_read(const struct sensor_bus *bus, void *state, struct hakios_sensor_sample out[SENSOR_CHIP_SAMPLES], unsigned *n)
{
	struct tmd3743 *s = state;
	const uint32_t both = SENSOR_BIT(HAKIOS_SENSOR_LIGHT) | SENSOR_BIT(HAKIOS_SENSOR_PROXIMITY);
	uint8_t status = 0;

	*n = 0;
	const char *why = sensor_read_regs(bus, TMD3743_ADDR, TMD3743_REG_STATUS, &status, 1);
	if (why != NULL) {
		return why;
	}
	if (!(status & (s->turn == TMD3743_LIGHT ? TMD3743_LIGHT_READY : TMD3743_PROX_READY))) {
		return ++s->nothing < TMD3743_NO_RESULT ? NULL : "no result for a long time: the chip does not measure";
	}
	const uint8_t gain = s->gain;
	why = s->turn == TMD3743_LIGHT ? tmd3743_read_light(bus, s, out, n) : tmd3743_read_prox(bus, s, out, n);
	if (why == NULL) {
		why = sensor_write_reg(bus, TMD3743_ADDR, TMD3743_REG_STATUS, status);  /* a one takes the bit away */
	}
	s->nothing = 0;
	if (why == NULL && ((s->types & both) == both || s->gain != gain)) {
		why = tmd3743_begin(bus, s, (s->types & both) != both ? s->turn : s->turn == TMD3743_LIGHT ? TMD3743_PROX : TMD3743_LIGHT);
	}
	return why;
}

static const struct sensor_chip tmd3743_chip = {
	.name = "TMD3743", .what = "light and proximity", .address = TMD3743_ADDR, .id_reg = TMD3743_REG_ID, .id = TMD3743_ID,
	.types = SENSOR_BIT(HAKIOS_SENSOR_LIGHT) | SENSOR_BIT(HAKIOS_SENSOR_PROXIMITY), .least_ms = 30,
	.start = tmd3743_start, .read = tmd3743_read, .stop = tmd3743_stop,
};

#endif /* _HAKIOS_TMD3743_H_ */
