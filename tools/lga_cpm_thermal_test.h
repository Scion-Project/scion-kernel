/* SPDX-License-Identifier: MIT-0 */
/*
 * The part of tools/lga_cpm_test.c about heat: the temperatures the CPM is asked for, its own notices when it is hot, and a
 * zone's stock settings. That file includes this one after its model of the CPM, make() and CHECK(), which are used here.
 */
#ifndef LGA_CPM_THERMAL_TEST_H
#define LGA_CPM_THERMAL_TEST_H

/* the CPM's own notices when it is hot: counted, never in the way of the end of a power-up, however many come */
static void
notice_tests(void)
{
	struct cpm k;
	struct cpm_client c;
	uint32_t state = 0, msg[CPM_MSG_WORDS];
	uint16_t v = 0;
	make(&k, &c);
	CHECK(cpm_start(&c, POLLS) == NULL, "started");
	k.notices = 3;
	k.zone_c[2] = 88;
	for (int i = 0; i < 5; i++) {
		CHECK(cpm_thermal_zone(&c, 2, &v, POLLS) == NULL && v == 88 && c.nkept == 0 && c.dropped == 0, "a response behind three notices");
	}
	CHECK(c.caps == 10, "two of the three are about the CPU's clocks");
	k.notices = 2;
	k.event_first = true;                   /* another subsystem's end, which has to be kept */
	CHECK(cpm_power_get(&c, CPM_SS_AOC, &state, POLLS) == NULL && c.nkept == 1 && cpm_event(&c, msg, POLLS) && msg[1] == CPM_SS_GPU, "the CPM's other messages still are");
	k.event_first = false;
	k.power_lag = 7;
	k.notice_waits = 1;
	CHECK(cpm_power_set(&c, CPM_SS_HSIO_N, true, POLLS, POLLS) == NULL, "a power-up while notices pour in: its end is found");
	k.power_lag = 0;
	unsigned waits = k.waits;
	CHECK(!cpm_event(&c, msg, 50) && k.waits <= waits + 50, "nothing but notices: the polls run out all the same");
}

static void
thermal_read_tests(void)
{
	struct cpm k;
	struct cpm_client c;
	uint16_t v = 7;
	make(&k, &c);
	CHECK(IS(cpm_thermal_zone(&c, 0, &v, POLLS), "the CPM's mailbox has not been started") && v == 7 && k.requests == 0,
	    "no temperature asked before the start, the answer left alone");
	CHECK(cpm_start(&c, POLLS) == NULL, "started");
	k.zone_c[0] = 41;
	k.zone_c[9] = 38;
	CHECK(cpm_thermal_zone(&c, 0, &v, POLLS) == NULL && v == 41 && k.last[1] == 0x00000001u && k.last[2] == 0 && k.last[3] == 0 &&
	    CPM_HDR_DST(k.last[0]) == 0x15 && CPM_HDR_SRC(k.last[0]) == 0x6f, "the big core's zone: command 1 to service 0x15, by hand");
	CHECK(cpm_thermal_zone(&c, 9, &v, POLLS) == NULL && v == 38 && k.last[1] == 0x00090001u, "the last zone");
	k.ntc_share[7] = 33000;
	CHECK(cpm_thermal_ntc(&c, 7, &v, POLLS) == NULL && v == 33000 && k.last[1] == 0x00070009u, "the thermistor by the chip: command 9");
	unsigned before = k.requests;
	CHECK(IS(cpm_thermal_zone(&c, 10, &v, POLLS), "no such zone") && IS(cpm_thermal_ntc(&c, 8, &v, POLLS), "no such thermistor") &&
	    k.requests == before && v == 33000, "one past each: not sent");
	static const struct { int8_t status; const char *why; } refusals[] = {
		{ -3, "the sensor is not ready" }, { -16, cpm_thermal_is_off }, { -17, "the CPM wants something else done first" },
		{ -31, "the sensor is in no state to be read" }, { 1, "the CPM refused the request about a temperature" },
		{ -128, "the CPM refused the request about a temperature" },
	};
	for (unsigned i = 0; i < sizeof(refusals) / sizeof(refusals[0]); i++) {
		k.thermal_status = refusals[i].status;
		v = 99;
		const char *why = cpm_thermal_zone(&c, 3, &v, POLLS);
		CHECK(IS(why, refusals[i].why) && v == 99 && c.started, "a refusal named, no temperature made up");
		CHECK(cpm_thermal_nothing_now(why) == (refusals[i].status == -3 || refusals[i].status == -16 || refusals[i].status == -31),
		    "off, not ready and asleep are no failure, the others are");
	}
	k.thermal_status = 0;
	CHECK(k.ntold == 0, "reading tells the CPM nothing");
	k.no_response = true;
	CHECK(IS(cpm_thermal_zone(&c, 0, &v, POLLS), "no response from the CPM") && !c.started && v == 99, "no answer: said, and the client stops");
}

/* every message of a zone's settings, as Android's module sends them, worked out by hand from the stock device tree */
static void
thermal_set_tests(void)
{
	struct cpm k;
	struct cpm_client c;
	static const uint32_t big[][3] = {
		{ 0x0000000f, 5, 0 }, { 0x0000050a, 2, 0 }, { 0x0000060a, 1, 0 }, { 0x0000000a, 68, 0 }, { 0x0000010a, 68, 0 },
		{ 0x0000020a, 50, 0 }, { 0x0000040a, 50, 0 }, { 0x00001a0b, 0, 0 },
		{ 0x00000003, 0x5f555014, 0x73666b61 }, { 0x00000004, 0x05050505, 0x03050205 }, { 0x00000005, 0x00010101, 0x02010101 },
	};
	static const uint32_t mem_trips[][3] = {
		{ 0x0008010b, 0, 0 }, { 0x00080003, 0x5f5a4614, 0x73696662 }, { 0x00080004, 0x04050505, 0x03696662 }, { 0x00080005, 0, 0x02000000 },
	};
	make(&k, &c);
	CHECK(cpm_start(&c, POLLS) == NULL, "started");
	CHECK(cpm_thermal_ntc_enable(&c, POLLS) == NULL && k.ntold == 1 && k.told[0][0] == 8 && k.told[0][1] == 0 && k.told[0][2] == 0,
	    "the thermistors measured: command 8 and nothing with it");
	k.ntold = 0;
	CHECK(cpm_thermal_set_stock(&c, 0, POLLS) == NULL && k.ntold == 11 && memcmp(k.told, big, sizeof(big)) == 0, "the big core's zone, word for word");
	k.ntold = 0;
	CHECK(cpm_thermal_set_stock(&c, 8, POLLS) == NULL && k.ntold == 11 && memcmp(k.told[7], mem_trips, sizeof(mem_trips)) == 0, "the memory's: no PI, its trips");
	unsigned before = k.requests;
	CHECK(IS(cpm_thermal_set_stock(&c, 10, POLLS), "no such zone") && k.requests == before, "a zone that is none: not sent");

	/* whatever zone: only the five commands that set a zone, no trip over 115, one of them "hot" */
	for (uint8_t z = 0; z < CPM_THERMAL_ZONES; z++) {
		k.ntold = 0;
		CHECK(cpm_thermal_set_stock(&c, z, POLLS) == NULL && k.ntold == 11, "every zone taken");
		for (unsigned i = 0; i < 11; i++) {
			uint32_t cmd = k.told[i][0] & 0xff;
			CHECK((cmd == 15 || cmd == 10 || cmd == 11 || (cmd >= 3 && cmd <= 5)) && k.told[i][0] >> 16 == z, "a command that sets this zone");
			for (unsigned b = 0; cmd == 3 && b < 8; b++) {
				uint32_t trip = k.told[i][1 + b / 4] >> (8 * (b % 4)) & 0xff;
				CHECK(trip >= 12 && trip <= 115 && (b == 7) == (trip == 115), "its trips: the last one 115, the others under it");
			}
			CHECK(cmd != 5 || k.told[i][2] >> 24 == 2, "the last trip is hot");
			CHECK(cmd != 11 || (k.told[i][0] >> 8 & 0xe4) == 0, "no table asked for that was not given");
		}
	}
	/* a refusal ends it there */
	for (int at = 0; at < 11; at++) {
		k.ntold = 0;
		k.thermal_refuses = at;
		CHECK(IS(cpm_thermal_set_stock(&c, 4, POLLS), "the CPM wants something else done first") && (int)k.ntold == at + 1 && c.started,
		    "refused: said, and nothing more sent for the zone");
	}
	k.thermal_refuses = -1;
	k.no_response = true;
	k.ntold = 0;
	CHECK(IS(cpm_thermal_set_stock(&c, 4, POLLS), "no response from the CPM") && !c.started && k.ntold == 0, "no answer: the client stops");
}

#endif /* LGA_CPM_THERMAL_TEST_H */
