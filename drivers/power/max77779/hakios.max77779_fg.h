/*
 * The Pixel 10's battery as its MAX77779 says it: the fuel gauge's registers turned into volts, amps, degrees and
 * amp-hours, and the charger's two status bytes turned into "on a cable" and "charging". Plain C with no kernel
 * headers, so that tools/max77779_test.c runs it on a computer (tools/max77779-test.sh). It reads through the
 * accessors it is given and has no way to write: nothing of the gauge's model, its learning, the charger's limits
 * or the chip's memory is this kernel's to change.
 *
 * The chip is two devices here: the gauge (16-bit registers, the low byte first) and the charger (8-bit registers).
 *
 * Units (the gauge's ModelGauge m5 core, with the current sense resistor in units of 10 micro-ohms; the Pixel 10's
 * device tree names none, and the chip's driver then takes 200, that is 2 milli-ohms):
 *   VCell              78.125 uV a count
 *   Current            1.5625 uV across the resistor a count, signed: 781.25 uA at 2 milli-ohms
 *   RepCap, FullCapRep, DesignCap   5 uVh across the resistor a count: 2.5 mAh at 2 milli-ohms
 *   RepSOC, Temp       1/256 of a percent, of a degree Celsius (Temp signed)
 *   Cycles             a quarter of a cycle a count
 *
 * Sources: the register numbers, the units, the identity in DevName and the charger's states are facts read from
 * Google's GPL-2.0 battery modules for the chip; none of their code is here. Not verified on a phone, and one thing
 * in particular: that Current is positive while the battery takes charge (Maxim's convention for this core).
 */
#ifndef _HAKIOS_MAX77779_FG_H_
#define _HAKIOS_MAX77779_FG_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* the gauge */
#define MAX77779_FG_STATUS      0x00
#define   MAX77779_FG_BST       (1u << 3)       /* no battery */
#define MAX77779_FG_REPCAP      0x06
#define MAX77779_FG_REPSOC      0x07
#define MAX77779_FG_FULLCAPREP  0x10
#define MAX77779_FG_CYCLES      0x17
#define MAX77779_FG_DESIGNCAP   0x18
#define MAX77779_FG_VCELL       0x1a
#define MAX77779_FG_TEMP        0x1b
#define MAX77779_FG_CURRENT     0x1c
#define MAX77779_FG_DEVNAME     0x21

/* the charger */
#define MAX77779_CHG_INT_OK     0xb6
#define   MAX77779_CHG_WCIN_OK  (1u << 5)       /* the wireless input has a good voltage */
#define   MAX77779_CHG_CHGIN_OK (1u << 6)       /* the USB input has */
#define MAX77779_CHG_DETAILS_01 0xb8
#define   MAX77779_CHG_DTLS     0x0fu

#define MAX77779_RSENSE_DEFAULT 200u            /* of 10 micro-ohms */

/* as hakios_battery_state wants them (hakios.battery.c) */
enum max77779_status {
	MAX77779_CHARGING = 1, MAX77779_DISCHARGING = 2, MAX77779_NOT_CHARGING = 3, MAX77779_FULL = 4,
};

struct max77779_io {
	const char *(*gauge16)(void *ctx, uint8_t reg, uint16_t *v);    /* NULL, or why not */
	const char *(*charger8)(void *ctx, uint8_t reg, uint8_t *v);
	void *ctx;
	uint16_t rsense;                                                /* of 10 micro-ohms */
};

struct max77779_reading {
	int32_t percent_hundredths, voltage_uv, temperature_hundredths;
	int32_t current_ua;                     /* more than 0 while the battery takes charge */
	int32_t charge_uah, full_uah, design_uah, cycles;
	bool present, external, wireless;
	enum max77779_status status;
};

/* whether DevName is a MAX77779 gauge's */
static inline bool
max77779_fg_is(uint16_t devname)
{
	uint8_t kind = (uint8_t)(devname >> 8);
	return kind == 0x62 || kind == 0x63 || kind == 0x51;
}

static inline int32_t
max77779_uv(uint16_t vcell)
{
	return (int32_t)((uint64_t)vcell * 78125 / 1000);
}

static inline int32_t
max77779_ua(uint16_t current, uint16_t rsense)
{
	return (int32_t)((int64_t)(int16_t)current * 156250 / rsense);
}

static inline int32_t
max77779_uah(uint16_t cap, uint16_t rsense)
{
	return (int32_t)((uint64_t)cap * 500000 / rsense);
}

static inline int32_t
max77779_hundredths(uint16_t v, bool is_signed)
{
	return is_signed ? (int32_t)(int16_t)v * 100 / 256 : (int32_t)((uint32_t)v * 100 / 256);
}

/* the charger's state (DETAILS_01's low four bits) and whether a cable gives power, as a status */
static inline enum max77779_status
max77779_status(uint8_t details, bool external)
{
	switch (details & MAX77779_CHG_DTLS) {
	case 0: case 1: case 2: case 3:         /* a dead battery's trickle, constant current, constant voltage, top-off */
		return MAX77779_CHARGING;
	case 4:                                 /* done */
		return external ? MAX77779_FULL : MAX77779_DISCHARGING;
	default:                                /* off: a timer, the battery's temperature, the watchdog, or no input */
		return external ? MAX77779_NOT_CHARGING : MAX77779_DISCHARGING;
	}
}

/*
 * One reading: NULL with *r filled, else why not and *r as it was. A chip that is not the gauge, or a voltage no
 * lithium cell has (under 2 V, over 5 V), is refused: what would be shown as the battery has to be one.
 */
static inline const char *
max77779_read(const struct max77779_io *io, struct max77779_reading *r)
{
	uint16_t name, status, soc, vcell, current, temp, cap, full, design, cycles;
	uint8_t ok, details;
	struct max77779_reading n;
	const char *why;
	if (io->rsense == 0) {
		return "the gauge has no sense resistor to count by";
	}
	if ((why = io->gauge16(io->ctx, MAX77779_FG_DEVNAME, &name)) != NULL) {
		return why;
	}
	if (!max77779_fg_is(name)) {
		return "what answers is not a MAX77779 gauge";
	}
	if ((why = io->gauge16(io->ctx, MAX77779_FG_STATUS, &status)) != NULL ||
	    (why = io->gauge16(io->ctx, MAX77779_FG_REPSOC, &soc)) != NULL ||
	    (why = io->gauge16(io->ctx, MAX77779_FG_VCELL, &vcell)) != NULL ||
	    (why = io->gauge16(io->ctx, MAX77779_FG_CURRENT, &current)) != NULL ||
	    (why = io->gauge16(io->ctx, MAX77779_FG_TEMP, &temp)) != NULL ||
	    (why = io->gauge16(io->ctx, MAX77779_FG_REPCAP, &cap)) != NULL ||
	    (why = io->gauge16(io->ctx, MAX77779_FG_FULLCAPREP, &full)) != NULL ||
	    (why = io->gauge16(io->ctx, MAX77779_FG_DESIGNCAP, &design)) != NULL ||
	    (why = io->gauge16(io->ctx, MAX77779_FG_CYCLES, &cycles)) != NULL ||
	    (why = io->charger8(io->ctx, MAX77779_CHG_INT_OK, &ok)) != NULL ||
	    (why = io->charger8(io->ctx, MAX77779_CHG_DETAILS_01, &details)) != NULL) {
		return why;
	}
	n.voltage_uv = max77779_uv(vcell);
	if (n.voltage_uv < 2000000 || n.voltage_uv > 5000000) {
		return "the gauge's voltage is no battery's";
	}
	n.percent_hundredths = max77779_hundredths(soc, false);
	if (n.percent_hundredths > 10000) {
		n.percent_hundredths = 10000;
	}
	n.temperature_hundredths = max77779_hundredths(temp, true);
	n.current_ua = max77779_ua(current, io->rsense);
	n.charge_uah = max77779_uah(cap, io->rsense);
	n.full_uah = max77779_uah(full, io->rsense);
	n.design_uah = max77779_uah(design, io->rsense);
	n.cycles = cycles / 4;
	n.present = !(status & MAX77779_FG_BST);
	n.wireless = (ok & MAX77779_CHG_WCIN_OK) != 0;
	n.external = n.wireless || (ok & MAX77779_CHG_CHGIN_OK) != 0;
	n.status = max77779_status(details, n.external);
	*r = n;
	return NULL;
}

#endif /* _HAKIOS_MAX77779_FG_H_ */
