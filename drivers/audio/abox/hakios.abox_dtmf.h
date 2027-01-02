/* SPDX-License-Identifier: MIT-0 */
/*
 * hakios.abox_dtmf.h: the keypad's tone heard on this phone during a call (the modem sends the key to the network; nothing
 * plays it here): a row's and a column's sine, each at about -16 dBFS at 48 kHz, added to what goes to RDMA0. Plain C, no
 * kernel calls: tools/abox-dtmf-test.sh.
 */
#ifndef HAKIOS_ABOX_DTMF_H
#define HAKIOS_ABOX_DTMF_H

#include <stdbool.h>
#include <stdint.h>

static volatile uint32_t dtmf_inc[2];   /* the phase's step a sample (2^32 a cycle), 0: no tone */
static uint32_t dtmf_phase[2];

static int32_t
dtmf_sine(uint32_t phase)
{
	static const int16_t quarter[65] = {
		0, 804, 1608, 2410, 3212, 4011, 4808, 5602, 6393, 7179, 7962, 8739, 9512,
		10278, 11039, 11793, 12539, 13279, 14010, 14732, 15446, 16151, 16846, 17530, 18204, 18868,
		19519, 20159, 20787, 21403, 22005, 22594, 23170, 23731, 24279, 24811, 25329, 25832, 26319,
		26790, 27245, 27683, 28105, 28510, 28898, 29268, 29621, 29956, 30273, 30571, 30852, 31113,
		31356, 31580, 31785, 31971, 32137, 32285, 32412, 32521, 32609, 32678, 32728, 32757, 32767,
	};
	uint32_t k = phase >> 24;       /* 256 steps a cycle */

	return k < 64 ? quarter[k] : k < 128 ? quarter[128 - k] : k < 192 ? -quarter[k - 128] : -quarter[256 - k];
}

/* the tone of a key (0-9 * #) from now on; anything else: none */
static void
dtmf_key(int key)
{
	static const char keys[] = "123456789*0#";
	static const uint32_t row[4] = { 62366504u, 68898434u, 76235670u, 84199255u };         /* 697 770 852 941 Hz */
	static const uint32_t col[3] = { 108179489u, 119543256u, 132159723u };                 /* 1209 1336 1477 Hz */

	for (uint32_t i = 0; key != 0 && i < sizeof(keys) - 1; i++) {
		if (keys[i] == key) {
			dtmf_inc[1] = col[i % 3];
			dtmf_inc[0] = row[i / 3];
			return;
		}
	}
	dtmf_inc[0] = dtmf_inc[1] = 0;
}

/* added to `count` stereo frames; false: there is no tone, and they are as they were */
static bool
dtmf_add(int16_t *frames, uint32_t count)
{
	uint32_t lo = dtmf_inc[0], hi = dtmf_inc[1];

	if (lo == 0 || hi == 0) {
		return false;
	}
	for (uint32_t i = 0; i < count; i++) {
		int32_t t = (dtmf_sine(dtmf_phase[0]) + dtmf_sine(dtmf_phase[1])) / 6;

		dtmf_phase[0] += lo;
		dtmf_phase[1] += hi;
		for (int c = 0; c < 2; c++) {
			int32_t v = frames[2 * i + c] + t;

			frames[2 * i + c] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
		}
	}
	return true;
}

#endif
