/* SPDX-License-Identifier: MIT-0 */
/*
 * The part of tools/lga_cpm_test.c about speed: the tables of hakios.cpm_speed.h. That file includes this one after its model of
 * the CPM, make() and CHECK(), which are used here.
 */
#ifndef LGA_CPM_SPEED_TEST_H
#define LGA_CPM_SPEED_TEST_H

static void
speed_tests(void)
{
	struct cpm k;
	struct cpm_client c;
	struct cpm_speed_table t[3] = { { .name = "cpu1g0" }, { .name = "gone", .found = true }, { .name = "fabhbwxy" } };
	make(&k, &c);
	CHECK(IS(cpm_speed_read(&c, t, 3, POLLS), "the CPM's mailbox has not been started") && k.requests == 0, "nothing asked before the start");
	CHECK(cpm_start(&c, POLLS) == NULL, "started");
	k.speed_domains = 3;
	k.speed_name[0] = "gmc";
	k.speed_name[1] = "cpu1g0";
	k.speed_name[2] = "fabhbwxy";           /* all eight characters, no end */
	k.speed_steps[0] = 9;
	k.speed_steps[1] = 5;
	k.speed_steps[2] = 32;
	k.speed_step[1][0] = 0x43e80bebu;       /* 3051 MHz, 1000 mV, fused off: only the bit nobody asks about */
	k.speed_step[1][1] = 0x03e84b2cu;       /* 2860 MHz, 1000 mV, usable */
	k.speed_step[1][4] = 0x02584133u;       /* 307 MHz, 600 mV */
	k.speed_step[1][5] = 0xffffffffu;       /* past the end of the table */
	k.speed_step[2][31] = 0x01f44064u;      /* 100 MHz, 500 mV */
	CHECK(cpm_speed_read(&c, t, 3, POLLS) == NULL && k.requests == 1 + 3 + 3 + 16, "the count, each name, and only the steps of the two that are there");
	CHECK(t[0].found && t[0].domain == 1 && t[0].steps == 5 && !t[1].found && t[2].found && t[2].domain == 2 && t[2].steps == 32, "which are there");
	CHECK(t[0].step[0].mhz == 3051 && !t[0].step[0].usable, "a step that is fused off keeps its place and is not usable");
	CHECK(t[0].step[1].mhz == 2860 && t[0].step[1].mv == 1000 && t[0].step[1].usable, "a step, by hand");
	CHECK(t[0].step[4].mhz == 307 && t[0].step[4].mv == 600 && t[0].step[4].usable && t[0].step[5].mhz == 0, "an odd number of steps: the last read, nothing past it");
	CHECK(t[2].step[31].mhz == 100 && t[2].step[31].usable, "the last of a full table");
	k.speed_steps[1] = 33;
	CHECK(IS(cpm_speed_read(&c, t, 3, POLLS), "a clock domain with no believable number of steps") && !t[0].found && c.started, "more steps than there can be");
	k.speed_steps[1] = 0;
	CHECK(IS(cpm_speed_read(&c, t, 3, POLLS), "a clock domain with no believable number of steps"), "none");
	k.speed_domains = 0;
	CHECK(IS(cpm_speed_read(&c, t, 3, POLLS), "the CPM named no believable number of clock domains"), "no domain");
	k.speed_domains = 49;
	CHECK(IS(cpm_speed_read(&c, t, 3, POLLS), "the CPM named no believable number of clock domains"), "too many");
	k.speed_domains = 3;
	k.speed_steps[1] = 5;
	k.no_response = true;
	CHECK(IS(cpm_speed_read(&c, t, 3, POLLS), "no response from the CPM") && !c.started, "no answer: said, and the client stops");
}

#endif
