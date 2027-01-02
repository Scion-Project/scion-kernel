/* SPDX-License-Identifier: MIT-0 */
/*
 * tools/max77705_charge_phones_test.c: the charging rules' per-phone numbers (hakios.max77705_charge.h, chg_phones) on a
 * computer, under the sanitizers (tools/max77705-charge-test.sh, with tools/max77705_charge_test.c, which checks the
 * rules themselves on the S9). For the S9, the S9+ (star2lte) and the Note9 (crownlte):
 *   - each phone's entry exactly Samsung's numbers for it (its own device tree; the lines below and in
 *     docs/devices/starlte-charging.md), and the rules the phones share (the bands, float, recharge) each phone's own;
 *   - a copy of a phone with any one current or session time above Samsung's is caught by the check (the test that
 *     fails if a limit above Samsung's is used);
 *   - each charger type through every temperature, both ways, and each session time, with the phone's numbers;
 *   - the iOS 16.5 guard's 5 V sequence (the rules, SIOP, a computer on the link, no 9 V) over a grid: never above
 *     Samsung's for the phone, its charger type, SIOP or a host, nor above its cold-band current at 15.0 C and down;
 *   - the S9 named, and not named (the iOS 27 guard): the same answers.
 */
#include <stdio.h>
#include <string.h>

#include "../drivers/power/max77705/hakios.max77705_charge.h"

static unsigned long checks, failures;

#define CHECK(cond, ...) do { checks++; if (!(cond)) { if (failures++ < 60) { printf("FAIL %s:%d: ", __FILE__, __LINE__); \
	printf(__VA_ARGS__); printf("\n"); } } } while (0)

#define BC_SDP  0x81
#define BC_CDP  0x82
#define BC_DCP  0x83
#define BC_NONE 0x00

/* as tools/max77705_charge_test.c's: VBUS valid, battery OK, fast charge, 4350 mV float, 25.0 C, 50 %, 3800 mV, 5 V */
static struct chg_in
healthy(uint8_t bc, uint32_t now)
{
	struct chg_in in = {
		.read_ok = true, .bc = bc, .vbadc = 2, .dtls00 = 3u << 5, .dtls01 = (3u << 4) | 1u,
		.cnfg00 = CHG_CNFG00_BUCK | CHG_CNFG00_CHG | CHG_CNFG00_WDTEN, .cnfg02 = 0x2b, .cnfg04 = 0x13, .cnfg09 = 0x77,
		.temp_ok = true, .temp_dc = 250, .chg_temp_ok = true, .chg_temp_dc = 300, .soc = 50, .vcell_mv = 3800,
		.now_s = now, .afc_wanted = false,
	};
	return in;
}

/*
 * Samsung's own numbers, as read in each phone's device tree of Scion-Project/android_kernel_samsung_exynos9810
 * (lineage-24.0, e5906667068e), arch/arm64/boot/dts/exynos/exynos9810-<phone>_eur_open_26.dts. Line numbers:
 *   star2lte: cable-info current_group_12 (USB, 4) 13830-13834, _3 (CDP, 5) 13776-13780, default (TA) 13759-13760,
 *             _1 (TIMEOUT, 30) 13764-13768, _4 (9V_TA, 6) 13782-13786; usb_/normal_/hv_charging_total_time 13668/13667/
 *             13666; swelling_* 13672-13678; siop_* 13691-13694; recharge_condition_* 13663-13664; chg_float_voltage
 *             13671; pre_afc_input_current 13708
 *   crownlte: current_group_12 13883-13887, _3 13829-13833, default 13812-13813, _1 13817-13821, _4 13835-13839;
 *             total times 13719/13718/13717; swelling_* 13723-13729; siop_* 13742-13745; recharge 13714-13715;
 *             chg_float_voltage 13722; pre_afc_input_current 13760
 *   starlte:  as docs/ios27/CHARGING.md (the S9's, unchanged)
 */
struct samsung_dts {
	const char *platform;
	uint32_t input[CHG_TYPES], charge[CHG_TYPES], session[CHG_TYPES];
	uint32_t low_temp_current, siop_in, siop_cc, siop_hv_in, siop_hv_cc;
	int32_t high_block, high_recov, low1_block, low1_recov, low2_block, low2_recov;
	uint32_t float_mv, recharge_mv, recharge_soc, pre_afc;
};

static const struct samsung_dts samsung[] = {
	{ "starlte", { 0, 475, 1500, 1800, 1650, 500 }, { 0, 550, 1500, 2100, 2150, 500 }, { 0, 36000, 18000, 18000, 10800, 18000 },
	  700, 1200, 1000, 500, 1000, 410, 390, 150, 200, 50, 100, 4350, 4280, 98, 500 },
	{ "star2lte", { 0, 475, 1500, 1800, 1650, 500 }, { 0, 550, 1500, 2100, 2500, 500 }, { 0, 36000, 18000, 18000, 10800, 18000 },
	  800, 1200, 1000, 500, 1000, 410, 390, 150, 200, 50, 100, 4350, 4280, 98, 500 },
	{ "crownlte", { 0, 475, 1500, 1800, 1650, 500 }, { 0, 550, 1500, 2100, 2850, 500 }, { 0, 36000, 18000, 18000, 10800, 18000 },
	  950, 1200, 1000, 500, 1000, 410, 390, 150, 200, 50, 100, 4350, 4280, 98, 500 },
};

/* every current of the phone's entry at most Samsung's for that phone, and every session time at most Samsung's */
static bool
phone_within_samsung(const struct chg_phone *p, const struct samsung_dts *d)
{
	for (int t = 0; t < CHG_TYPES; t++) {
		if (p->limits[t].input_ma > d->input[t] || p->limits[t].charge_ma > d->charge[t] ||
		    p->limits[t].session_s > d->session[t]) {
			return false;
		}
	}
	return p->low_temp_charge_ma <= d->low_temp_current && p->siop_input_ma <= d->siop_in &&
	       p->siop_charge_ma <= d->siop_cc && p->siop_hv_input_ma <= d->siop_hv_in && p->siop_hv_charge_ma <= d->siop_hv_cc;
}

/* the S9+'s or the Note9's cable, the phone named: a healthy reading */
static struct chg_in
healthy_on(const struct chg_phone *p, uint8_t bc, uint32_t now)
{
	struct chg_in in = healthy(bc, now);

	in.phone = p;
	return in;
}

static void
phones(void)
{
	CHECK(CHG_PHONES == sizeof(samsung) / sizeof(samsung[0]), "a Samsung table for every phone");
	CHECK(chg_phone_of("starlte") == &chg_phones[0] && chg_phone_of("star2lte") == &chg_phones[1] &&
	    chg_phone_of("crownlte") == &chg_phones[2], "the phones by platform");
	CHECK(chg_phone_of(NULL) == NULL && chg_phone_of("") == NULL && chg_phone_of("star") == NULL &&
	    chg_phone_of("star2lteX") == NULL && chg_phone_of("crownltf") == NULL && chg_phone_of("beyond1lte") == NULL,
	    "no rules for any other name");
	for (int t = 0; t < CHG_TYPES; t++) {
		CHECK(chg_phones[0].limits[t].input_ma == chg_limits[t].input_ma &&
		    chg_phones[0].limits[t].charge_ma == chg_limits[t].charge_ma &&
		    chg_phones[0].limits[t].session_s == chg_limits[t].session_s, "the S9's entry is chg_limits (type %d)", t);
	}
	CHECK(chg_phones[0].low_temp_charge_ma == CHG_LOW_TEMP_CHARGE_MA && chg_phones[0].siop_input_ma == CHG_SIOP_INPUT_MA &&
	    chg_phones[0].siop_charge_ma == CHG_SIOP_CHARGE_MA, "the S9's entry is the S9's defines");

	for (unsigned i = 0; i < CHG_PHONES; i++) {
		const struct chg_phone *p = &chg_phones[i];
		const struct samsung_dts *d = &samsung[i];

		CHECK(strcmp(p->platform, d->platform) == 0, "phone %u is %s", i, d->platform);
		/* exactly Samsung's (a lower number would be safe, but would not be the phone's own) */
		for (int t = 0; t < CHG_TYPES; t++) {
			CHECK(p->limits[t].input_ma == d->input[t] && p->limits[t].charge_ma == d->charge[t] &&
			    p->limits[t].session_s == d->session[t], "%s type %d: %u/%u mA %u s, Samsung's %u/%u %u", p->platform, t,
			    p->limits[t].input_ma, p->limits[t].charge_ma, p->limits[t].session_s, d->input[t], d->charge[t],
			    d->session[t]);
			CHECK(t == CHG_NONE || chg_input_ma_of(chg_input_code(p->limits[t].input_ma)) == p->limits[t].input_ma,
			    "%s type %d: input exactly encodable", p->platform, t);
			CHECK(t == CHG_NONE || chg_charge_ma_of(chg_charge_code(p->limits[t].charge_ma)) == p->limits[t].charge_ma,
			    "%s type %d: charge exactly encodable", p->platform, t);
		}
		CHECK(p->low_temp_charge_ma == d->low_temp_current && p->siop_input_ma == d->siop_in &&
		    p->siop_charge_ma == d->siop_cc && p->siop_hv_input_ma == d->siop_hv_in && p->siop_hv_charge_ma == d->siop_hv_cc,
		    "%s: the cold band's and SIOP's currents are Samsung's", p->platform);
		CHECK(chg_charge_ma_of(chg_charge_code(p->low_temp_charge_ma)) == p->low_temp_charge_ma,
		    "%s: the cold band's current exactly encodable", p->platform);
		/* the rules every phone shares (the defines) are each phone's own */
		CHECK(d->high_block == T_STOP_HIGH_DC && d->high_recov == T_RESUME_HIGH_DC && d->low1_block == T_REDUCE_DC &&
		    d->low1_recov == T_UNREDUCE_DC && d->low2_block == T_STOP_LOW_DC && d->low2_recov == T_RESUME_LOW_DC,
		    "%s: the bands are Samsung's", p->platform);
		CHECK(d->float_mv == CHG_FLOAT_MAX_MV && d->recharge_mv == RECHARGE_MV && d->recharge_soc == RECHARGE_SOC &&
		    d->pre_afc == CHG_PRE_AFC_INPUT_MA, "%s: float, recharge and pre-AFC are Samsung's", p->platform);

		/* the test that fails if a limit above Samsung's is used: the check itself, and a copy of the phone with any
		 * one current 25 mA (or a session one second) above Samsung's is refused by it */
		CHECK(phone_within_samsung(p, d), "%s: within Samsung's", p->platform);
		for (int t = CHG_SDP; t < CHG_TYPES; t++) {
			struct chg_phone up = *p;

			up.limits[t].input_ma += 25;
			CHECK(!phone_within_samsung(&up, d), "%s type %d: an input above Samsung's is caught", p->platform, t);
			up = *p;
			up.limits[t].charge_ma += 50;
			CHECK(!phone_within_samsung(&up, d), "%s type %d: a charge current above Samsung's is caught", p->platform, t);
			up = *p;
			up.limits[t].session_s += 1;
			CHECK(!phone_within_samsung(&up, d), "%s type %d: a longer session is caught", p->platform, t);
		}
		{
			struct chg_phone up = *p;

			up.low_temp_charge_ma += 50;
			CHECK(!phone_within_samsung(&up, d), "%s: a cold-band current above Samsung's is caught", p->platform);
			up = *p;
			up.siop_input_ma += 25;
			CHECK(!phone_within_samsung(&up, d), "%s: a SIOP input above Samsung's is caught", p->platform);
			up = *p;
			up.siop_charge_ma += 50;
			CHECK(!phone_within_samsung(&up, d), "%s: a SIOP charge above Samsung's is caught", p->platform);
		}

		/* each charger type through every temperature, both ways, with this phone's numbers */
		{
			static const uint8_t bcs[] = { BC_SDP, BC_CDP, BC_DCP, 0x80 };

			for (unsigned b = 0; b < sizeof(bcs); b++) {
				enum chg_type ty = chg_type_of_bc(bcs[b]);
				struct chg_state s;
				struct chg_out o;
				bool hot = false, cold = true, red = true;

				chg_state_reset(&s, 0);
				for (int32_t t = -300; t < 450; t++) {
					struct chg_in in = healthy_on(p, bcs[b], 2000 + (uint32_t)(t + 300));

					in.temp_dc = t;
					o = chg_step(&s, &in);
					if (t >= T_STOP_HIGH_DC) hot = true;
					if (t >= T_RESUME_LOW_DC) cold = false;
					if (t >= T_UNREDUCE_DC) red = false;
					CHECK(o.enable == (!hot && !cold), "%s type %d up at %d: enable %d", p->platform, ty, t, o.enable);
					if (o.enable) {
						uint32_t cc = red && d->charge[ty] > d->low_temp_current ? d->low_temp_current : d->charge[ty];

						CHECK(o.input_ma == d->input[ty] && o.charge_ma == cc, "%s type %d at %d: %u/%u, Samsung's %u/%u",
						    p->platform, ty, t, o.input_ma, o.charge_ma, d->input[ty], cc);
					}
				}
				for (int32_t t = 449; t >= -300; t--) {
					struct chg_in in = healthy_on(p, bcs[b], 3000 + (uint32_t)(449 - t));

					in.temp_dc = t;
					o = chg_step(&s, &in);
					if (t <= T_RESUME_HIGH_DC) hot = false;
					if (t <= T_STOP_LOW_DC) cold = true;
					if (t <= T_REDUCE_DC) red = true;
					CHECK(o.enable == (!hot && !cold), "%s type %d down at %d", p->platform, ty, t);
					CHECK(!o.enable || o.charge_ma <= (red ? d->low_temp_current : d->charge[ty]),
					    "%s type %d down at %d: charge %u", p->platform, ty, t, o.charge_ma);
				}
				/* the session's time is this phone's */
				chg_state_reset(&s, 0);
				for (uint32_t t = 0; t <= d->session[ty] + 20; t += 5) {
					struct chg_in in = healthy_on(p, bcs[b], t);

					o = chg_step(&s, &in);
					CHECK(t + 5 >= d->session[ty] || o.enable, "%s type %d at %u s: on", p->platform, ty, t);
				}
				CHECK(!o.enable && o.why == WHY_EXPIRED, "%s type %d: off after %u s", p->platform, ty, d->session[ty]);
			}
		}

		/* the guard's own sequence at 5 V (as hakios.max77705_guard.h: SIOP, a host, no 9 V), over a grid: never above
		 * Samsung's 5 V numbers for this phone, never 9 V */
		{
			static const uint8_t bcs[] = { BC_NONE, BC_SDP, BC_CDP, BC_DCP, 0x80, 0x85 };
			static const int32_t temps[] = { -300, 0, 50, 51, 100, 150, 151, 200, 250, 390, 391, 409, 410, 449, 450, 600 };
			static const uint8_t vbadcs[] = { 0, 2, 3, 6, 8 };

			for (unsigned b = 0; b < sizeof(bcs); b++)
			for (unsigned t = 0; t < sizeof(temps) / sizeof(temps[0]); t++)
			for (unsigned v = 0; v < sizeof(vbadcs); v++)
			for (unsigned siop = 0; siop < 2; siop++)
			for (unsigned host = 0; host < 2; host++) {
				struct chg_state s;
				struct chg_in in = healthy_on(p, bcs[b], 100);
				struct chg_out o;
				uint32_t max_in = 0, max_cc = 0;

				chg_state_reset(&s, 0);
				in.temp_dc = temps[t];
				in.vbadc = vbadcs[v];
				for (int k = 0; k < 3; k++) {   /* a few polls: the hysteresis settled */
					in.now_s++;
					o = chg_step(&s, &in);
				}
				if (o.enable && siop) {
					chg_siop_cap_phone(&o, s.type, in.vbadc, p);
				}
				if (o.enable && host) {
					chg_host_cap_phone(&o, p);
				}
				o.ask_9v = false;
				CHECK(s.type != CHG_AFC_9V, "%s: no 9 V session without a 9 V answer", p->platform);
				for (int ty = CHG_SDP; ty < CHG_TYPES; ty++) {
					if (ty == CHG_AFC_9V) {
						continue;
					}
					max_in = d->input[ty] > max_in ? d->input[ty] : max_in;
					max_cc = d->charge[ty] > max_cc ? d->charge[ty] : max_cc;
				}
				CHECK(o.input_ma <= max_in && o.charge_ma <= max_cc, "%s: %u/%u above Samsung's 5 V highest", p->platform,
				    o.input_ma, o.charge_ma);
				CHECK(o.input_ma <= d->input[s.type] && o.charge_ma <= d->charge[s.type], "%s type %d: %u/%u above Samsung's",
				    p->platform, s.type, o.input_ma, o.charge_ma);
				CHECK(!siop || !o.enable || (o.input_ma <= d->siop_in && o.charge_ma <= d->siop_cc), "%s: SIOP %u/%u",
				    p->platform, o.input_ma, o.charge_ma);
				CHECK(!host || !o.enable || (o.input_ma <= d->input[CHG_CDP] && o.charge_ma <= d->charge[CHG_CDP]),
				    "%s: a host %u/%u", p->platform, o.input_ma, o.charge_ma);
				CHECK(!o.enable || (temps[t] > T_STOP_LOW_DC && temps[t] < T_STOP_HIGH_DC), "%s: charging at %d", p->platform,
				    temps[t]);
				CHECK(!o.enable || temps[t] > T_REDUCE_DC || o.charge_ma <= d->low_temp_current, "%s: cold band %u at %d",
				    p->platform, o.charge_ma, temps[t]);
			}
		}
		/* a wall charger at 25 C: the phone's 1800/2100; in use 1200/1000; at 12 C its cold-band current */
		{
			struct chg_state s;
			struct chg_in in = healthy_on(p, BC_DCP, 100);
			struct chg_out o;

			chg_state_reset(&s, 100);
			o = chg_step(&s, &in);
			CHECK(o.enable && o.input_ma == 1800 && o.charge_ma == 2100, "%s DCP %u/%u", p->platform, o.input_ma, o.charge_ma);
			chg_siop_cap_phone(&o, s.type, in.vbadc, p);
			CHECK(o.input_ma == 1200 && o.charge_ma == 1000, "%s DCP in use %u/%u", p->platform, o.input_ma, o.charge_ma);
			in.temp_dc = 120;
			in.now_s++;
			o = chg_step(&s, &in);
			CHECK(o.enable && o.charge_ma == d->low_temp_current, "%s DCP at 12 C: %u", p->platform, o.charge_ma);
		}
	}
	/* the S9 named and not named: the same answers (the iOS 27 guard names none) */
	{
		struct chg_state a, b;

		chg_state_reset(&a, 0);
		chg_state_reset(&b, 0);
		for (int32_t t = -300; t < 450; t += 7) {
			struct chg_in x = healthy(BC_DCP, 10 + (uint32_t)(t + 300)), y = healthy_on(&chg_phones[0], BC_DCP, 10 + (uint32_t)(t + 300));
			struct chg_out ox, oy;

			x.temp_dc = y.temp_dc = t;
			ox = chg_step(&a, &x);
			oy = chg_step(&b, &y);
			CHECK(ox.enable == oy.enable && ox.input_ma == oy.input_ma && ox.charge_ma == oy.charge_ma && ox.why == oy.why,
			    "the S9 named or not at %d", t);
		}
	}
}


int
main(void)
{
	phones();
	printf("max77705_charge_phones_test: %lu checks, %lu failures\n", checks, failures);
	return failures != 0;
}
