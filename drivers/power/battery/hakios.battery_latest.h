/* SPDX-License-Identifier: MIT-0 */
/*
 * The last state a fuel gauge's driver reported, kept for the power source to ask for: what stands between
 * hakios_battery_report() and the IOPMPowerSource of a kernel tree that has its own (the ios-27 tree's SweetBattery).
 * Plain C, no kernel types: run on a computer (tools/battery-latest-test.sh).
 *
 * A report is kept only if it can be a lithium cell's (a battery that is there, 2.5 to 4.6 V, 0 to 100 %): a gauge that
 * answers zeros or 0xffff must not become "0 %" on the screen, which makes iOS shut down. A kept report is given out
 * until it is BATTERY_LATEST_STALE_S old: after that the gauge has stopped answering and the power source goes back to
 * saying it does not know.
 */
#ifndef HAKIOS_BATTERY_LATEST_H
#define HAKIOS_BATTERY_LATEST_H

#include <stdint.h>

#define BATTERY_LATEST_UV_MIN   2500000
#define BATTERY_LATEST_UV_MAX   4600000
#define BATTERY_LATEST_STALE_S  120u

struct battery_reading {
	int32_t percent_hundredths;     /* 0..10000 */
	int32_t voltage_uv;
	int32_t current_ua;             /* more than 0 while the battery takes charge */
	int32_t temperature_hundredths; /* of a degree Celsius */
	int32_t present, external;
	int32_t status;                 /* Linux's POWER_SUPPLY_STATUS_*: 1 charging, 2 discharging, 3 not charging, 4 full */
	int32_t charge_uah, full_uah;   /* 0 when not known */
	int32_t usb_type;               /* Linux's POWER_SUPPLY_USB_TYPE_*: 1 SDP, 2 DCP, 3 CDP; what is on the cable */
	int32_t usb_uv, usb_ua;         /* what it offers; 0 when not known */
};

struct battery_latest {
	struct battery_reading reading;
	uint64_t at_s;                  /* when it was kept */
	uint32_t kept, refused;
};

/* what the power source publishes, in its own units */
struct battery_shown {
	unsigned percent;               /* 0..100, rounded */
	unsigned mv;
	int ma;
	unsigned charge_mah, full_mah;  /* 0 when not known */
	int temperature_centi;
	int external, charging, full;
	int adapter;                    /* BATTERY_ADAPTER_* */
	unsigned adapter_ma, adapter_mv;        /* offered, not taken; 0 with no cable */
};

/* what is on the cable, numbered as the power source's own publishAdapter() takes it */
#define BATTERY_ADAPTER_NONE    0
#define BATTERY_ADAPTER_SDP     1               /* a computer's port */
#define BATTERY_ADAPTER_CDP     2               /* a computer's port made for charging */
#define BATTERY_ADAPTER_DCP     3               /* a charger */
#define BATTERY_ADAPTER_OTHER   5

static inline int
battery_latest_ok(const struct battery_reading *r)
{
	return r->present == 1 &&
	       r->voltage_uv >= BATTERY_LATEST_UV_MIN && r->voltage_uv <= BATTERY_LATEST_UV_MAX &&
	       r->percent_hundredths >= 0 && r->percent_hundredths <= 10000;
}

static inline int
battery_latest_adapter(const struct battery_reading *r)
{
	if (r->external != 1) {
		return BATTERY_ADAPTER_NONE;
	}
	switch (r->usb_type) {
	case 1: return BATTERY_ADAPTER_SDP;
	case 2: return BATTERY_ADAPTER_DCP;
	case 3: return BATTERY_ADAPTER_CDP;
	default: return BATTERY_ADAPTER_OTHER;
	}
}

/* 1 if the reading was kept */
static inline int
battery_latest_put(struct battery_latest *l, const struct battery_reading *r, uint64_t now_s)
{
	if (!battery_latest_ok(r)) {
		l->refused++;
		return 0;
	}
	l->reading = *r;
	l->at_s = now_s;
	l->kept++;
	return 1;
}

/* 1 and *s filled if there is a reading and it is not stale */
static inline int
battery_latest_get(const struct battery_latest *l, uint64_t now_s, struct battery_shown *s)
{
	const struct battery_reading *r = &l->reading;

	/* (unsigned: a clock that went back makes the age huge, so not known) */
	if (l->kept == 0 || now_s - l->at_s > BATTERY_LATEST_STALE_S) {
		return 0;
	}
	s->percent = (unsigned)((r->percent_hundredths + 50) / 100);
	s->mv = (unsigned)((r->voltage_uv + 500) / 1000);
	s->ma = r->current_ua / 1000;
	s->charge_mah = r->charge_uah > 0 ? (unsigned)(r->charge_uah / 1000) : 0;
	s->full_mah = r->full_uah > 0 ? (unsigned)(r->full_uah / 1000) : 0;
	s->temperature_centi = r->temperature_hundredths;
	s->external = r->external == 1;
	s->full = s->external && (r->status == 4 || s->percent >= 100);
	s->charging = s->external && r->status == 1 && !s->full;
	s->adapter = battery_latest_adapter(r);
	s->adapter_ma = s->external && r->usb_ua > 0 ? (unsigned)(r->usb_ua / 1000) : 0;
	s->adapter_mv = s->external && r->usb_uv > 0 ? (unsigned)(r->usb_uv / 1000) : 0;
	return 1;
}

#endif /* HAKIOS_BATTERY_LATEST_H */
