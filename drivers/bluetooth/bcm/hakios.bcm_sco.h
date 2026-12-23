/* SPDX-License-Identifier: MIT-0 */
/*
 * Where a Broadcom controller takes and gives the sound of a call (SCO): on its own sound pins, or on the serial port in HCI's
 * packets like everything else. Plain C with no kernel headers, run against a simulated controller by tools/bt_kctl_test.c.
 *
 * Read and Write SCO PCM Int Param, 0xFC1D and 0xFC1C: five bytes, the first where the sound goes (0 the pins, 1 the transport,
 * which is HCI, 2 a codec, 3 I2S), then the pins' rate, frame, sync and clock. Linux describes them in its device tree binding
 * brcm,bt-pcm-int-params and its btbcm.c. Only the first is changed here, and it is read back.
 */
#ifndef _HAKIOS_BCM_SCO_H_
#define _HAKIOS_BCM_SCO_H_

#include "hakios.bcm_link.h"

#define BCM_WRITE_SCO_PCM       0xFC1C
#define BCM_READ_SCO_PCM        0xFC1D
#define BCM_SCO_PCM_LEN         5
#define BCM_SCO_TRANSPORT       1

/* A call's sound on the serial port, from now until the controller is patched again. False: it is where it was (said) */
static inline bool
bcm_sco_to_host(struct bcm_link *l)
{
	uint8_t ret[255], p[BCM_SCO_PCM_LEN], n = 0, was;

	if (!bcm_link_command(l, BCM_READ_SCO_PCM, NULL, 0, ret, &n, BCM_LINK_TIMEOUT_MS, false) || n < BCM_SCO_PCM_LEN) {
		l->ops->log("bt: 7: where a call's sound goes was not told: left as it is\n");
		return false;
	}
	memcpy(p, ret, sizeof(p));
	was = p[0];
	p[0] = BCM_SCO_TRANSPORT;
	if (was != BCM_SCO_TRANSPORT && !bcm_link_command(l, BCM_WRITE_SCO_PCM, p, sizeof(p), NULL, NULL, BCM_LINK_TIMEOUT_MS, false)) {
		return false;
	}
	n = 0;
	if (!bcm_link_command(l, BCM_READ_SCO_PCM, NULL, 0, ret, &n, BCM_LINK_TIMEOUT_MS, false) || n < BCM_SCO_PCM_LEN ||
	    memcmp(ret, p, sizeof(p)) != 0) {
		l->ops->log("bt: 7: a call's sound was to go to the serial port, and the chip does not say it does\n");
		return false;
	}
	l->ops->log("bt: 7: a call's sound goes on the serial port (it was at %u)\n", was);
	return true;
}

#endif /* _HAKIOS_BCM_SCO_H_ */
