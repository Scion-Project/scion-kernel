/* SPDX-License-Identifier: MIT-0 */
/*
 * hakios_battery_report() for a kernel tree whose power source is its own (the ios-27 tree's SweetBattery, on a board
 * whose gauge is one of this repository's drivers: the Pixel 10's MAX77779, drivers/power/max77779). The gauge's driver
 * reports; this keeps the last report that can be a battery's (hakios.battery_latest.h, plain C, run on a computer by
 * tools/battery-latest-test.sh); the power source asks with hakios_battery_latest() when it polls. The other trees have
 * drivers/power/battery/hakios.battery.c and HakiosBattery for this, and never build this file.
 *
 * Nothing here touches hardware. kern.hakios.battery_kept and battery_refused count the reports. Not run on a phone.
 */
#include <stdint.h>
#include <string.h>
#include <kern/clock.h>
#include <kern/locks.h>
#include <sys/sysctl.h>
#include <sys/hakios.input.h>
#if __has_include(<sys/hakios.battery_shown.h>)        /* the ios-27 tree's: what its power source asks with */
#include <sys/hakios.battery_shown.h>
#define HAVE_SHOWN 1
#endif
#include "hakios.battery_latest.h"

static LCK_GRP_DECLARE(latest_group, "hakios.battery_latest");
static LCK_MTX_DECLARE(latest_lock, &latest_group);
static struct battery_latest latest;

static uint64_t
now_s(void)
{
	clock_sec_t s;
	clock_usec_t us;

	clock_get_system_microtime(&s, &us);
	return (uint64_t)s;
}

void
hakios_battery_report(const struct hakios_battery_state *b)
{
	struct battery_reading r;

	if (b == NULL || b->size < sizeof(*b)) {
		return;
	}
	memset(&r, 0, sizeof(r));
	r.percent_hundredths = b->percent_hundredths;
	r.voltage_uv = b->voltage_uv;
	r.current_ua = b->current_ua;
	r.temperature_hundredths = b->temperature_hundredths;
	r.present = b->present;
	r.external = b->external;
	r.status = b->status;
	r.charge_uah = b->charge_uah;
	r.full_uah = b->full_uah;
	r.usb_type = b->usb_type;
	r.usb_uv = b->usb_voltage_uv;
	r.usb_ua = b->usb_current_ua;
	lck_mtx_lock(&latest_lock);
	(void)battery_latest_put(&latest, &r, now_s());
	lck_mtx_unlock(&latest_lock);
}

#ifdef HAVE_SHOWN
/*
 * 1 and *out filled if a gauge has reported within the last two minutes; 0: the power source does not know.
 * (struct hakios_battery_shown is the tree's, sys/hakios.battery_shown.h: the power source does not read this directory's headers.)
 */
int
hakios_battery_latest(struct hakios_battery_shown *out)
{
	struct battery_shown s;
	int have;

	lck_mtx_lock(&latest_lock);
	have = battery_latest_get(&latest, now_s(), &s);
	lck_mtx_unlock(&latest_lock);
	if (have) {
		out->percent = s.percent;
		out->mv = s.mv;
		out->ma = s.ma;
		out->charge_mah = s.charge_mah;
		out->full_mah = s.full_mah;
		out->temperature_centi = s.temperature_centi;
		out->external = s.external;
		out->charging = s.charging;
		out->full = s.full;
#ifdef HAKIOS_BATTERY_SHOWN_ADAPTER              /* a tree whose struct has what is on the cable, too */
		out->adapter = s.adapter;
		out->adapter_ma = s.adapter_ma;
		out->adapter_mv = s.adapter_mv;
#endif
	}
	return have;
}

/* for the temperature drivers, as in hakios.battery.c: whole degrees; -273 without a report of the last two minutes. (Here, as
 * only this tree has no other: the others take it from hakios.battery.c or hakios.stubs.c.) */
int
hakios_battery_temperature(void)
{
	struct hakios_battery_shown s;

	return hakios_battery_latest(&s) ? s.temperature_centi / 100 : -273;
}
#endif /* HAVE_SHOWN */

SYSCTL_DECL(_kern_hakios);
SYSCTL_UINT(_kern_hakios, OID_AUTO, battery_kept, CTLFLAG_RD | CTLFLAG_LOCKED, &latest.kept, 0,
    "reports of a fuel gauge kept for the power source");
SYSCTL_UINT(_kern_hakios, OID_AUTO, battery_refused, CTLFLAG_RD | CTLFLAG_LOCKED, &latest.refused, 0,
    "reports of a fuel gauge refused: no battery, or not a lithium cell's voltage or charge");
