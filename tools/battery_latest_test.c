/* SPDX-License-Identifier: MIT-0 */
/* drivers/power/battery/hakios.battery_latest.h on a computer: tools/battery-latest-test.sh */
#include <stdio.h>
#include <string.h>
#include "hakios.battery_latest.h"

static unsigned checks, failed;
#define CHECK(c) do { checks++; if (!(c)) { failed++; printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static struct battery_reading
good(void)
{
	struct battery_reading r;
	memset(&r, 0, sizeof(r));
	r.percent_hundredths = 6349; r.voltage_uv = 3987400; r.current_ua = -412900; r.temperature_hundredths = 2715;
	r.present = 1; r.external = 0; r.status = 2; r.charge_uah = 3123900; r.full_uah = 4920000;
	return r;
}

int
main(void)
{
	struct battery_latest l;
	struct battery_shown s;
	struct battery_reading r = good();

	/* nothing reported: nothing known */
	memset(&l, 0, sizeof(l));
	CHECK(!battery_latest_get(&l, 100, &s));

	/* a discharging phone, and its units */
	CHECK(battery_latest_put(&l, &r, 1000) == 1 && l.kept == 1 && l.refused == 0);
	memset(&s, 0xa5, sizeof(s));
	CHECK(battery_latest_get(&l, 1000, &s) == 1);
	CHECK(s.percent == 63 && s.mv == 3987 && s.ma == -412 && s.charge_mah == 3123 && s.full_mah == 4920);
	CHECK(s.temperature_centi == 2715 && s.external == 0 && s.charging == 0 && s.full == 0);
	r.percent_hundredths = 6350;
	battery_latest_put(&l, &r, 1000); battery_latest_get(&l, 1000, &s);
	CHECK(s.percent == 64);                 /* rounded, not cut */
	r.voltage_uv = 3987500;
	battery_latest_put(&l, &r, 1000); battery_latest_get(&l, 1000, &s);
	CHECK(s.mv == 3988);

	/* it goes stale after two minutes, at the second */
	CHECK(battery_latest_get(&l, 1000 + 120, &s) == 1);
	CHECK(battery_latest_get(&l, 1000 + 121, &s) == 0);
	CHECK(battery_latest_get(&l, 999, &s) == 0);    /* a clock that went back: not known */

	/* what cannot be a battery is refused and the last good one stays */
	{
		struct battery_reading bad;
		unsigned before = l.kept;
		bad = good(); bad.present = 0;                  CHECK(!battery_latest_put(&l, &bad, 1001));
		bad = good(); bad.present = 2;                  CHECK(!battery_latest_put(&l, &bad, 1001));
		bad = good(); bad.voltage_uv = 0;               CHECK(!battery_latest_put(&l, &bad, 1001));
		bad = good(); bad.voltage_uv = 2499999;         CHECK(!battery_latest_put(&l, &bad, 1001));
		bad = good(); bad.voltage_uv = 4600001;         CHECK(!battery_latest_put(&l, &bad, 1001));
		bad = good(); bad.voltage_uv = 5119921;         CHECK(!battery_latest_put(&l, &bad, 1001));   /* 0xffff of the gauge */
		bad = good(); bad.percent_hundredths = -1;      CHECK(!battery_latest_put(&l, &bad, 1001));
		bad = good(); bad.percent_hundredths = 10001;   CHECK(!battery_latest_put(&l, &bad, 1001));
		CHECK(l.kept == before && l.refused == 8);
		CHECK(battery_latest_get(&l, 1001, &s) == 1 && s.mv == 3988);
		bad = good(); bad.voltage_uv = 2500000; bad.percent_hundredths = 0;      CHECK(battery_latest_put(&l, &bad, 1001));
		battery_latest_get(&l, 1001, &s); CHECK(s.percent == 0 && s.mv == 2500);
		bad = good(); bad.voltage_uv = 4600000; bad.percent_hundredths = 10000;  CHECK(battery_latest_put(&l, &bad, 1001));
		battery_latest_get(&l, 1001, &s); CHECK(s.percent == 100 && s.mv == 4600 && s.full == 0);     /* no cable: not "full" */
	}

	/* on a cable: charging, then full by the charger's word, then full by the charge alone; never both */
	r = good(); r.external = 1; r.status = 1; r.current_ua = 1500000;
	battery_latest_put(&l, &r, 2000); battery_latest_get(&l, 2000, &s);
	CHECK(s.external == 1 && s.charging == 1 && s.full == 0 && s.ma == 1500);
	r.status = 4;
	battery_latest_put(&l, &r, 2000); battery_latest_get(&l, 2000, &s);
	CHECK(s.external == 1 && s.charging == 0 && s.full == 1);
	r.status = 1; r.percent_hundredths = 9950;
	battery_latest_put(&l, &r, 2000); battery_latest_get(&l, 2000, &s);
	CHECK(s.percent == 100 && s.charging == 0 && s.full == 1);
	r.status = 3; r.percent_hundredths = 8000;             /* cable in, charger holding off */
	battery_latest_put(&l, &r, 2000); battery_latest_get(&l, 2000, &s);
	CHECK(s.external == 1 && s.charging == 0 && s.full == 0);
	r.external = 0; r.status = 1;                           /* "charging" with no cable is not believed */
	battery_latest_put(&l, &r, 2000); battery_latest_get(&l, 2000, &s);
	CHECK(s.external == 0 && s.charging == 0 && s.full == 0);
	r.external = 2;                                         /* only 1 is a cable */
	battery_latest_put(&l, &r, 2000); battery_latest_get(&l, 2000, &s);
	CHECK(s.external == 0);

	/* capacities not known stay 0 */
	r = good(); r.charge_uah = 0; r.full_uah = -5000000;
	battery_latest_put(&l, &r, 3000); battery_latest_get(&l, 3000, &s);
	CHECK(s.charge_mah == 0 && s.full_mah == 0);

	/* what is on the cable, and nothing of it with none */
	{
		static const struct { int32_t usb; int adapter; } types[] = { { 0, 5 }, { 1, 1 }, { 2, 3 }, { 3, 2 }, { 4, 5 }, { 5, 5 }, { 6, 5 } };
		for (unsigned i = 0; i < sizeof(types) / sizeof(types[0]); i++) {
			r = good(); r.external = 1; r.usb_type = types[i].usb; r.usb_ua = 1500000; r.usb_uv = 5075000;
			battery_latest_put(&l, &r, 3000); battery_latest_get(&l, 3000, &s);
			CHECK(s.adapter == types[i].adapter && s.adapter_ma == 1500 && s.adapter_mv == 5075);
			r.external = 0;
			battery_latest_put(&l, &r, 3000); battery_latest_get(&l, 3000, &s);
			CHECK(s.adapter == 0 && s.adapter_ma == 0 && s.adapter_mv == 0);
		}
		r = good(); r.external = 1; r.usb_type = 1; r.usb_ua = -1000000; r.usb_uv = -5000000;
		battery_latest_put(&l, &r, 3000); battery_latest_get(&l, 3000, &s);
		CHECK(s.adapter == 1 && s.adapter_ma == 0 && s.adapter_mv == 0);
	}

	/* every charge from 0 to 100 %: within half a percent of what was reported, never over 100 */
	for (int p = 0; p <= 10000; p++) {
		r = good(); r.percent_hundredths = p;
		CHECK(battery_latest_put(&l, &r, 4000) && battery_latest_get(&l, 4000, &s));
		CHECK(s.percent <= 100 && (int)s.percent * 100 - p <= 50 && p - (int)s.percent * 100 < 50);
	}
	printf("battery-latest-test: %u checks, %u failed\n", checks, failed);
	return failed != 0;
}
