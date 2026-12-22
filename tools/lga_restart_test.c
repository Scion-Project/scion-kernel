/* SPDX-License-Identifier: MIT-0 */
/* drivers/soc/lga/restart/hakios.lga_restart.h on a computer: tools/lga-restart-test.sh */
#include <stdio.h>
#include "hakios.lga_restart.h"

static unsigned checks, failed;
#define CHECK(c) do { checks++; if (!(c)) { failed++; printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

int
main(void)
{
	uint32_t s;

	/* PSCI 1.0 (Arm DEN 0022), SMC32 calls: SYSTEM_OFF 0x84000008, SYSTEM_RESET 0x84000009 */
	CHECK(lga_restart_psci(LGA_END_OFF, 1) == 0x84000008u && lga_restart_psci(LGA_END_OFF, 0) == 0x84000008u);
	CHECK(lga_restart_psci(LGA_END_RESTART, 1) == 0x84000009u && lga_restart_psci(LGA_END_RESTART, 0) == 0x84000009u);
	/* a panic restarts unless told to stay; it never powers the phone off */
	CHECK(lga_restart_psci(LGA_END_PANIC, 1) == 0x84000009u);
	CHECK(lga_restart_psci(LGA_END_PANIC, 0) == 0);
	/* nothing else is this file's: no call */
	CHECK(lga_restart_psci(LGA_END_OTHER, 1) == 0 && lga_restart_psci(LGA_END_OTHER, 0) == 0);
	CHECK(lga_restart_psci((enum lga_end_kind)17, 1) == 0);

	/* the timed restart: 0 is none, 5 s to a day is taken, the rest refused with no time set */
	s = 99; CHECK(lga_restart_after(0, &s) == 0 && s == 0);
	for (uint32_t n = 1; n < 5; n++) {
		s = 99; CHECK(lga_restart_after(n, &s) == -1 && s == 0);
	}
	s = 99; CHECK(lga_restart_after(5, &s) == 1 && s == 5);
	s = 99; CHECK(lga_restart_after(120, &s) == 1 && s == 120);
	s = 99; CHECK(lga_restart_after(86400, &s) == 1 && s == 86400);
	s = 99; CHECK(lga_restart_after(86401, &s) == -1 && s == 0);
	s = 99; CHECK(lga_restart_after(0xffffffffu, &s) == -1 && s == 0);
	printf("lga-restart-test: %u checks, %u failed\n", checks, failed);
	return failed != 0;
}
