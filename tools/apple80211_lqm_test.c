/* SPDX-License-Identifier: MIT-0 */
/*
 * Host test of drivers/wifi/hakios.apple80211_lqm.h (tools/apple80211-lqm-test.sh builds it under the sanitizers): the
 * link and RSSI events as iOS 27 reads them, from what the radio measured, with nothing made up when the noise floor is
 * not measured; the events' size as the kernel counts it; the bars iOS 27 shows for an RSSI, checked against its
 * thresholds (3 bars at -69 dBm and above, 2 from -84 to -70, 1 below) over the whole range a radio reports.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../drivers/wifi/hakios.apple80211_lqm.h"

static int failed;

#define CHECK(what, ok) do { if (!(ok)) { printf("FAILED: %s (line %d)\n", what, __LINE__); failed++; } } while (0)

static uint8_t
byte_at(const void *p, size_t offset)
{
	return ((const uint8_t *)p)[offset];
}

static int16_t
i16_at(const void *p, size_t offset)
{
	int16_t v;

	memcpy(&v, (const uint8_t *)p + offset, sizeof(v));
	return v;
}

static int32_t
i32_at(const void *p, size_t offset)
{
	int32_t v;

	memcpy(&v, (const uint8_t *)p + offset, sizeof(v));
	return v;
}

/* all bytes from `from` on are zero */
static int
zero_from(const void *p, size_t from, size_t size)
{
	for (size_t i = from; i < size; i++) {
		if (byte_at(p, i) != 0) {
			return 0;
		}
	}
	return 1;
}

static void
rssi_event(void)
{
	struct apple80211_rssi_changed e;

	/* iOS 27's layout, the noise measured: RSSI, the core's RSSI, SNR, noise; nothing else */
	memset(&e, 0xa5, sizeof(e));
	hakios_lqm_rssi_event(&e, true, -65, -91, 433, 390);
	CHECK("27: has_rssi at 0", byte_at(&e, 0) == 1);
	CHECK("27: rssi at 4", i32_at(&e, 4) == -65);
	CHECK("27: has_per_core at 8", byte_at(&e, 8) == 1);
	CHECK("27: the core's RSSI at 9", (int8_t)byte_at(&e, 9) == -65);
	CHECK("27: no second core (0x80) at 10", byte_at(&e, 10) == 0x80);
	CHECK("27: has_snr at 0xb", byte_at(&e, 0xb) == 1);
	CHECK("27: snr at 0xc = rssi - noise", i16_at(&e, 0xc) == 26);
	CHECK("27: has_noise at 0xe", byte_at(&e, 0xe) == 1);
	CHECK("27: noise at 0x10", i16_at(&e, 0x10) == -91);
	CHECK("27: no CCA (has_cca at 0x12 clear)", byte_at(&e, 0x12) == 0 && byte_at(&e, 0x13) == 0);
	CHECK("27: nothing after 0x12 (no rates in 27's frame-count fields)", zero_from(&e, 0x12, sizeof(e)));
	CHECK("27: the unused bytes are zero", byte_at(&e, 1) == 0 && byte_at(&e, 2) == 0 && byte_at(&e, 3) == 0 &&
	    byte_at(&e, 0xf) == 0);

	/* the noise not measured (0, or out of range): no SNR and no noise, not a stand-in */
	int unknown[] = { 0, 1, -1, -39, -121, -200, 40 };
	for (size_t i = 0; i < sizeof(unknown) / sizeof(unknown[0]); i++) {
		memset(&e, 0xa5, sizeof(e));
		hakios_lqm_rssi_event(&e, true, -70, unknown[i], 0, 0);
		CHECK("27, noise unknown: RSSI told", byte_at(&e, 0) == 1 && i32_at(&e, 4) == -70);
		CHECK("27, noise unknown: no SNR, no noise", byte_at(&e, 0xb) == 0 && i16_at(&e, 0xc) == 0 &&
		    byte_at(&e, 0xe) == 0 && i16_at(&e, 0x10) == 0);
		CHECK("27, noise unknown: nothing after", zero_from(&e, 0x12, sizeof(e)));
	}

	/* a signal at or under the floor: SNR 0, not negative */
	hakios_lqm_rssi_event(&e, true, -95, -91, 0, 0);
	CHECK("SNR under the floor is 0", byte_at(&e, 0xb) == 1 && i16_at(&e, 0xc) == 0);
	hakios_lqm_rssi_event(&e, true, -91, -91, 0, 0);
	CHECK("SNR at the floor is 0", i16_at(&e, 0xc) == 0);

	/* 16.5's layout: the rates at 0x40, no per-core RSSI */
	memset(&e, 0xa5, sizeof(e));
	hakios_lqm_rssi_event(&e, false, -58, 0, 433, 390);
	CHECK("16.5: rssi", byte_at(&e, 0) == 1 && i32_at(&e, 4) == -58);
	CHECK("16.5: no per-core", byte_at(&e, 8) == 0 && byte_at(&e, 9) == 0 && byte_at(&e, 10) == 0);
	CHECK("16.5: no noise unknown", byte_at(&e, 0xb) == 0 && byte_at(&e, 0xe) == 0);
	CHECK("16.5: tx rate, fallback, rx rate", i32_at(&e, 0x40) == 433 && i32_at(&e, 0x44) == 433 && i32_at(&e, 0x48) == 390);
	CHECK("16.5: nothing after the rates", zero_from(&e, 0x4c, sizeof(e)));
}

static void
link_event(void)
{
	struct apple80211_link_changed l;

	memset(&l, 0xa5, sizeof(l));
	hakios_lqm_link_event(&l, 1, -62, -90);
	CHECK("up: not down, not involuntary, no reason", byte_at(&l, 0) == 0 && byte_at(&l, 0x10) == 0 && i32_at(&l, 0x14) == 0);
	CHECK("up: rssi at 4", i32_at(&l, 4) == -62);
	CHECK("up: snr at 8, noise at 0xa", i16_at(&l, 8) == 28 && i16_at(&l, 0xa) == -90);
	CHECK("up: the rest zero", zero_from(&l, 0x18, sizeof(l)) && byte_at(&l, 1) == 0 && byte_at(&l, 0xc) == 0);

	hakios_lqm_link_event(&l, 1, -62, 0);
	CHECK("up, noise unknown: rssi, no snr or noise", i32_at(&l, 4) == -62 && i16_at(&l, 8) == 0 && i16_at(&l, 0xa) == 0);

	hakios_lqm_link_event(&l, 0, -62, -90);
	CHECK("left when asked: down, not involuntary, reason 0, nothing heard", byte_at(&l, 0) == 1 && byte_at(&l, 0x10) == 0 &&
	    i32_at(&l, 0x14) == 0 && i32_at(&l, 4) == 0 && i16_at(&l, 8) == 0 && i16_at(&l, 0xa) == 0);

	hakios_lqm_link_event(&l, 60 /* ETIMEDOUT, say */, -62, -90);
	CHECK("lost: down, involuntary, reason 4", byte_at(&l, 0) == 1 && byte_at(&l, 0x10) == 1 && i32_at(&l, 0x14) == 4 &&
	    i32_at(&l, 4) == 0);
}

/* a join's outcome where iOS 27 reads it, and nothing else in the event */
static void
assoc_done(void)
{
	static const int32_t results[] = { 1, 2, 9, 21 };
	struct apple80211_assoc_done d;

	for (size_t i = 0; i < sizeof(results) / sizeof(results[0]); i++) {
		memset(&d, 0xaa, sizeof(d));
		hakios_assoc_done_event(&d, (uint32_t)results[i]);
		CHECK("join: the status at 0x214", i32_at(&d, 0x214) == results[i]);
		CHECK("join: the status is here, at 0x218", i32_at(&d, 0x218) == 1);
		memset((uint8_t *)&d + 0x214, 0, 8);
		CHECK("join: nothing else told", zero_from(&d, 0, sizeof(d)));
	}
	CHECK("join: 0x21c bytes, 580 as the kernel counts them: over one mbuf, within a cluster", sizeof(d) == 0x21c &&
	    hakios_lqm_kev_size(sizeof(d)) == 580 && hakios_lqm_kev_size(sizeof(d)) <= HAKIOS_LQM_KEV_CLUSTER);
}

static void
sizes(void)
{
	/* the RSSI event: over one mbuf (what the kernel refused), within a cluster (what it takes now) */
	CHECK("the RSSI event is 632 bytes as the kernel counts it", hakios_lqm_kev_size(sizeof(struct apple80211_rssi_changed)) == 632);
	CHECK("... more than one mbuf (MSIZE 512)", hakios_lqm_kev_size(sizeof(struct apple80211_rssi_changed)) > HAKIOS_LQM_KEV_MBUF);
	CHECK("... and within a cluster", hakios_lqm_kev_size(sizeof(struct apple80211_rssi_changed)) <= HAKIOS_LQM_KEV_CLUSTER);
	CHECK("the link event fits one mbuf", hakios_lqm_kev_size(sizeof(struct apple80211_link_changed)) <= HAKIOS_LQM_KEV_MBUF);
	CHECK("an event without data fits one mbuf", hakios_lqm_kev_size(0) == 40);
}

/*
 * The bars: iOS 27's status bar shows ceil(3 x scaled RSSI), at least 1, while associated. The thresholds are where the
 * scaled RSSI crosses 1/3 and 2/3: -85 and -70 dBm exactly (at -70 it is 2/3, which is 2 bars). Checked at every dBm a
 * radio can report against the table, and that the bars never fall as the signal rises.
 */
static void
bars(void)
{
	static const struct { int rssi; unsigned bars; } table[] = {
		{ -30, 3 }, { -50, 3 }, { -65, 3 }, { -69, 3 }, { -70, 2 }, { -73, 2 }, { -80, 2 }, { -84, 2 }, { -85, 1 },
		{ -90, 1 }, { -100, 1 }, { -127, 1 },
	};
	unsigned before = 0;

	for (size_t i = 0; i < sizeof(table) / sizeof(table[0]); i++) {
		char what[64];

		snprintf(what, sizeof(what), "%d dBm is %u bars", table[i].rssi, table[i].bars);
		CHECK(what, hakios_lqm_bars_expected(table[i].rssi) == table[i].bars);
	}
	for (int rssi = -127; rssi < 0; rssi++) {
		unsigned b = hakios_lqm_bars_expected(rssi);

		CHECK("1 to 3 bars", b >= 1 && b <= 3);
		CHECK("never fewer bars for a stronger signal", b >= before);
		before = b;
	}
}

static void
known(void)
{
	CHECK("RSSI: -1 .. -127 dBm is a measurement", hakios_lqm_rssi_known(-1) && hakios_lqm_rssi_known(-127));
	CHECK("RSSI: 0 and more, or under -127, is not", !hakios_lqm_rssi_known(0) && !hakios_lqm_rssi_known(5) &&
	    !hakios_lqm_rssi_known(-128));
	CHECK("noise: -40 .. -120 dBm is a measurement", hakios_lqm_noise_known(-40) && hakios_lqm_noise_known(-92) &&
	    hakios_lqm_noise_known(-120));
	CHECK("noise: 0 (not measured) and the absurd are not", !hakios_lqm_noise_known(0) && !hakios_lqm_noise_known(-39) &&
	    !hakios_lqm_noise_known(-121));
}

static void
names(void)
{
	CHECK("CURRENT_NETWORK is 103", strcmp(hakios_lqm_type_name(103), "CURRENT_NETWORK") == 0);
	CHECK("RSSI is 16, NOISE 17", strcmp(hakios_lqm_type_name(16), "RSSI") == 0 && strcmp(hakios_lqm_type_name(17), "NOISE") == 0);
	CHECK("an unknown type is ?", strcmp(hakios_lqm_type_name(390), "?") == 0 && strcmp(hakios_lqm_type_name(-1), "?") == 0);
}

int
main(void)
{
	rssi_event();
	link_event();
	assoc_done();
	sizes();
	bars();
	known();
	names();
	if (failed != 0) {
		printf("apple80211_lqm_test: %d FAILED\n", failed);
		return 1;
	}
	printf("apple80211_lqm_test: the link and RSSI events, a join's outcome, their sizes and the bars hold\n");
	return 0;
}
