/* SPDX-License-Identifier: MIT-0 */
/* drivers/input/ssp/hub/hakios.ssp_logmask.h on the host (tools/ssp-logmask-test.sh); the hub text below is made up. */
#include <stdio.h>
#include <string.h>
#include "../drivers/input/ssp/hub/hakios.ssp_logmask.h"

static int bad;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); bad++; } } while (0)

static int
line(struct shub_logmask *m, const char *s, char *out, size_t outsz)
{
	return shub_logmask_line(m, (const uint8_t *)s, (uint16_t)strlen(s), out, outsz);
}

int
main(void)
{
	struct shub_logmask m = { 0 };
	char out[160];
	const char *fix = "$497827I ONCHIP_NMEA[0] $GPGGA,120000.00,1111.1111,N,02222.2222,W,1,08,0.9,10.0,M,,,,*00";
	uint8_t raw[4] = { 'a', 0x01, 0x7f, 'b' };
	int printed = 0;

	/* before the engine is used: the text, as before */
	CHECK(line(&m, "[SSP_MCU] LCD On_Off 1", out, sizeof(out)) == 1);
	CHECK(strcmp(out, "[SSP_MCU] LCD On_Off 1") == 0);
	CHECK(shub_logmask_line(&m, raw, 4, out, sizeof(out)) == 1 && strcmp(out, "a..b") == 0);
	CHECK(line(&m, "abcdef", out, 4) == 1 && strcmp(out, "abc") == 0);
	CHECK(m.held == 0);

	/* used: nothing of the text, the count at 1 and every SLM_EVERY */
	shub_logmask_gnss_used(&m);
	CHECK(line(&m, fix, out, sizeof(out)) == 1);
	CHECK(strstr(out, "GPGGA") == NULL && strstr(out, "1111") == NULL && strstr(out, "NMEA") == NULL);
	CHECK(strncmp(out, "1 hub log records not printed", 29) == 0);
	for (unsigned i = 2; i <= 3 * SLM_EVERY; i++) {
		int r = line(&m, fix, out, sizeof(out));
		if (r) {
			printed++;
			CHECK(strstr(out, "1111") == NULL);
			if (i == SLM_EVERY) CHECK(strncmp(out, "256 hub", 7) == 0);
			if (i == 3 * SLM_EVERY) CHECK(strncmp(out, "768 hub", 7) == 0);
		}
	}
	CHECK(printed == 3);
	CHECK(m.held == 3 * SLM_EVERY);
	CHECK(line(&m, fix, out, 2) == 0);      /* 769: held quietly */
	m.held = SLM_EVERY - 1;
	CHECK(line(&m, fix, out, 2) == 1 && strcmp(out, "2") == 0);     /* a small buffer: cut, still terminated */
	m.held = (4294967295u / SLM_EVERY) * SLM_EVERY - 1u;  /* a ten-digit count prints whole */
	CHECK(line(&m, fix, out, sizeof(out)) == 1 && strncmp(out, "4294967040 hub", 14) == 0);

	/* it stays on: no way back in this boot but the boot-arg */
	CHECK(m.gnss_used);

	/* shub_logtext=1: everything printed, nothing counted */
	struct shub_logmask all = { .print_all = true };
	shub_logmask_gnss_used(&all);
	CHECK(line(&all, fix, out, sizeof(out)) == 1 && strncmp(out, fix, 40) == 0);
	CHECK(all.held == 0);

	if (bad) {
		printf("ssp_logmask_test: %d failed\n", bad);
		return 1;
	}
	printf("ssp_logmask_test: all passed\n");
	return 0;
}
