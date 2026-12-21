/* SPDX-License-Identifier: MIT-0 */
/*
 * tools/dwc3_tune_test.c: what a SoC has a say in when its DWC3 is set up as a USB device (drivers/usb/
 * hakios.dwc3_tune.h). The Galaxy S9's table has to give, for any value a register can hold, what hakios.dwc3_core.c wrote
 * before the table was there (written out below as literal bits: that phone's link is known to work). The Tensor G5's
 * has to give the values worked out by hand from its 19.2 MHz clock. Built and run by tools/dwc3-tune-test.sh.
 */
#include <stdio.h>
#include <stdlib.h>
#include "hakios.exynos_usb_tune.h"
#include "hakios.lga_usb_port.h"

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "dwc3_tune_test: line %d: %s\n", __LINE__, #x); exit(1); } } while (0)

static uint32_t seed = 12345;

static uint32_t
next(void)
{
	seed = seed * 1664525u + 1013904223u;
	return seed ^ (seed >> 13);
}

static void
s9(uint32_t v, uint32_t id)
{
	const struct dwc3_tune *t = &exynos9810_dwc3_tune;
	bool usb31 = (id >> 16) == 0x3331u;
	uint32_t bus = v | (1u << 0) | (1u << 3);

	CHECK(dwc3_tune_gusb2(t, v, false) == (v & ~((1u << 30) | (1u << 8) | (1u << 6))));
	CHECK(dwc3_tune_gusb2(t, v, true) == ((v & ~((1u << 30) | (1u << 8))) | (1u << 6)));
	CHECK(dwc3_tune_gctl(t, v) == ((v & ~((3u << 4) | (3u << 12))) | (2u << 12) | (1u << 10)));
	if (usb31 || id >= 0x5533220au) {
		bus |= GSBUSCFG0_REQINFO;
	}
	CHECK(dwc3_tune_gsbuscfg0(t, v, id) == bus);
	CHECK((v | t->gsbuscfg1_set) == (v | GSBUSCFG1_BREQLIMIT(3)));
	CHECK(dwc3_tune_guctl(t, v) == ((v & ~(0x3ffu << 22)) | (0x14u << 22) | GUCTL_USBHSTINAUTORETRYEN));
	CHECK(t->refclk_hz == 0 && t->sof_30mhz == 0 && t->reset_settle_ms == 0);     /* GFLADJ is not written */
	CHECK(dwc3_tune_gfladj(t, v) == v);
}

static void
lga(uint32_t v)
{
	const struct dwc3_tune *t = &lga_dwc3_tune;
	uint32_t f = dwc3_tune_gfladj(t, v);

	CHECK(dwc3_tune_gctl(t, v) == ((v & ~((3u << 4) | (3u << 12))) | (2u << 12)));
	CHECK(dwc3_tune_gusb2(t, v, false) == (v & ~((1u << 8) | (1u << 6))));
	/* single INCR4 bursts: of the eight burst bits, bit 1 alone; no request info */
	CHECK(dwc3_tune_gsbuscfg0(t, v, 0x33313130u) == ((v & ~0xffu) | 2u));
	/* 19.2 MHz: 52.083 ns, so 52; the .083 is 125000 x (52.0833 / 52 - 1) = 200 steps; 480 / 19.2 = 25 = 12 and a half */
	CHECK(dwc3_tune_guctl(t, v) >> 22 == 52);
	CHECK((dwc3_tune_guctl(t, v) & 0x3fffffu) == (v & 0x3fffffu));
	CHECK(((f >> 8) & 0x3fffu) == 200);
	CHECK(((f >> 24) & 0x7fu) == 12 && f >> 31 == 1);
	CHECK((f >> 23) & 1u);
	CHECK((f & 0xffu) == ((v & 0x40u) | 0xa0u));    /* the frame length and "use this one"; bit 6 is not ours */
	CHECK((f & (1u << 22)) == (v & (1u << 22)));    /* nor bit 22 */
	CHECK(t->reset_settle_ms >= 50);
}

int
main(void)
{
	static const uint32_t ids[] = { 0x55332209u, 0x5533220au, 0x5533300au, 0x33313130u, 0x33313830u };
	struct dwc3_tune t = { .gctl_set = GCTL_PRTCAPDIR_MASK, .refclk_hz = 24000000 };

	for (unsigned i = 0; i < sizeof(ids) / sizeof(ids[0]); i++) {
		CHECK(dwc3_is_known(ids[i]));
		CHECK(dwc3_is_usb31(ids[i]) == (i >= 3));
		s9(0, ids[i]);
		s9(~0u, ids[i]);
		for (int n = 0; n < 20000; n++) {
			s9(next(), ids[i]);
		}
	}
	CHECK(!dwc3_is_known(0) && !dwc3_is_known(~0u) && !dwc3_is_known(0x33320000u));
	lga(0);
	lga(~0u);
	for (int n = 0; n < 20000; n++) {
		lga(next());
	}
	/* a table cannot make this kernel a USB host, whatever it says */
	CHECK((dwc3_tune_gctl(&t, 0) & GCTL_PRTCAPDIR_MASK) == GCTL_PRTCAP_DEVICE);
	/* 24 MHz: 41 ns, 20 twice into 480; no odd half; the low-power choice only where the table makes it */
	CHECK(dwc3_refclk_ns(24000000) == 41);
	CHECK(dwc3_tune_gfladj(&t, 0) >> 24 == 10);
	CHECK((dwc3_tune_gfladj(&t, 0) & (1u << 23)) == 0);
	CHECK((dwc3_tune_gfladj(&t, 0x20u) & 0xffu) == 0x20u);
	/* no clock, or one GUCTL has no room for: the register keeps its value */
	CHECK(dwc3_refclk_ns(0) == 0 && dwc3_refclk_ns(32768) == 0);
	t.refclk_hz = 0;
	CHECK(dwc3_tune_guctl(&t, 0x12345678u) == 0x12345678u && dwc3_tune_gfladj(&t, 0x12345678u) == 0x12345678u);
	printf("dwc3_tune_test: ok\n");
	return 0;
}
