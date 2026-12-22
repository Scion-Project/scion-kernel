/* SPDX-License-Identifier: MIT-0 */
/*
 * The way to the Pixel 10's panel: the command interface (CRI) of the DSI host the boot loader left running. A DCS
 * command is a header word, and for a long one payload words before it, stored to two FIFOs; an answer is read from two
 * more. Those two FIFOs are the only registers this driver stores to (wr() refuses any other), and the only commands
 * that reach them are the ones hakios.lga_panel.h lists (lga_panel_may_send) and the reads below. The host's clocks,
 * its PHY, its mode and its interrupts stay as the boot loader left them. The register facts and their sources are in
 * hakios.lga_panel.h. Status: written and host-tested (tools/lga-panel-test.sh); NOT run on a Pixel 10.
 */

#include <stdint.h>
#include <kern/clock.h>
#include <mach/mach_time.h>
#include <machine/machine_routines.h>
#include <sys/errno.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include "hakios.lga_panel_internal.h"

#define CRI_TIMEOUT_US          25000
#define READ_TIMEOUT_US         50000
#define CRI_WORDS               1       /* the longest command sent is three bytes: one payload word */

static vm_offset_t dsi;

static uint32_t
rd(uint32_t off)
{
	return *(volatile uint32_t *)(dsi + off);
}

static void
wr(uint32_t off, uint32_t value)
{
	/* the only stores of this driver: the command interface's header and payload FIFOs */
	if (off != LGA_DSI_CRI_TX_HDR && off != LGA_DSI_CRI_TX_PLD) {
		say("lga_panel: refused a store to %x\n", off);
		return;
	}
	*(volatile uint32_t *)(dsi + off) = value;
	__asm__ volatile ("dsb sy" ::: "memory");
}

int
lga_dsi_map(uint64_t base)
{
	dsi = ml_io_map((vm_offset_t)base, LGA_DSI_SIZE);
	return dsi != 0 ? 0 : ENXIO;
}

uint32_t
lga_dsi_reg(uint32_t offset)
{
	return offset < LGA_DSI_SIZE ? rd(offset & ~3u) : 0;
}

/* wait for CORE_STATUS & mask == want; 0, or ETIMEDOUT */
static int
wait_status(uint32_t mask, uint32_t want, uint32_t us)
{
	uint64_t deadline, now;

	nanoseconds_to_absolutetime((uint64_t)us * NSEC_PER_USEC, &deadline);
	deadline += mach_absolute_time();
	do {
		if ((rd(LGA_DSI_CORE_STATUS) & mask) == want) {
			return 0;
		}
		delay(10);
		now = mach_absolute_time();
	} while (now < deadline);
	return ETIMEDOUT;
}

int
lga_dsi_read(uint8_t dcs, uint8_t *out, uint32_t want, uint32_t *n)
{
	uint32_t hdr;

	*n = 0;
	if (dcs != GS_DCS_GET_POWER_MODE && dcs != GS_DCS_EXTINFO_0 && dcs != GS_DCS_EXTINFO_1 && dcs != GS_DCS_EXTINFO_2 &&
	    dcs != GS_DCS_GET_BRIGHTNESS && dcs != GS_DCS_GET_PPS) {
		return EPERM;
	}
	if (wait_status(LGA_DSI_CRI_BUSY, 0, CRI_TIMEOUT_US) != 0) {
		return EBUSY;
	}
	/* an answer left from before is read and dropped */
	for (int i = 0; i < 8 && (rd(LGA_DSI_CORE_STATUS) & LGA_DSI_CRI_RD_AVAIL); i++) {
		(void)rd(LGA_DSI_CRI_RX_HDR);
	}
	wr(LGA_DSI_CRI_TX_HDR, lga_cri_short(DSI_DT_SET_MAX_RETURN, (uint8_t)want, 0, 1));
	if (wait_status(LGA_DSI_CRI_BUSY, 0, CRI_TIMEOUT_US) != 0) {
		return EBUSY;
	}
	wr(LGA_DSI_CRI_TX_HDR, lga_cri_read(dcs, 1));
	if (wait_status(LGA_DSI_CRI_RD_AVAIL, LGA_DSI_CRI_RD_AVAIL, READ_TIMEOUT_US) != 0) {
		return ETIMEDOUT;
	}
	hdr = rd(LGA_DSI_CRI_RX_HDR);
	if (!lga_cri_reply_is_data(hdr)) {
		say("lga_panel: read %x: answer %x is not data\n", dcs, hdr);
		return EIO;
	}
	if (lga_cri_reply_is_long(hdr)) {
		uint32_t count = (hdr >> 8) & 0xFFFF, w = 0;
		for (uint32_t i = 0; i < count && i < want; i++) {
			if ((i & 3) == 0) {
				w = rd(LGA_DSI_CRI_RX_PLD);
			}
			out[i] = (uint8_t)(w >> (8 * (i & 3)));
			*n = i + 1;
		}
		return 0;
	}
	out[0] = (uint8_t)(hdr >> 8);
	out[1] = (uint8_t)(hdr >> 16);
	*n = (hdr & 0x3F) == 0x22 ? 2 : 1;
	return 0;
}

int
lga_dsi_send(const uint8_t *bytes, uint32_t len)
{
	uint32_t hdr = 0, words[CRI_WORDS];
	int n;

	if (!lga_panel_may_send(bytes, len)) {
		return EPERM;
	}
	n = lga_cri_cmd(bytes, len, &hdr, words, CRI_WORDS);
	if (n < 0) {
		return EINVAL;
	}
	if (wait_status(LGA_DSI_CRI_BUSY, 0, CRI_TIMEOUT_US) != 0) {
		return EBUSY;
	}
	/* a long command's bytes first, then the header that sends them */
	for (int i = 0; i < n; i++) {
		wr(LGA_DSI_CRI_TX_PLD, words[i]);
	}
	wr(LGA_DSI_CRI_TX_HDR, hdr);
	return wait_status(LGA_DSI_CRI_BUSY, 0, CRI_TIMEOUT_US) == 0 ? 0 : EBUSY;
}

int
lga_dsi_send_seq(const struct gs_panel_seq *seq)
{
	int error;

	if (!lga_panel_seq_ok(seq)) {
		return EPERM;
	}
	for (uint32_t i = 0; i < seq->count; i++) {
		error = lga_dsi_send(seq->cmd[i].bytes, seq->cmd[i].len);
		if (error != 0) {
			say("lga_panel: command %x, %u of %u of a sequence: not sent (%d); the rest is not\n", seq->cmd[i].bytes[0],
			    i + 1, seq->count, error);
			return error;
		}
		if (seq->cmd[i].wait_ms != 0) {
			delay_for_interval(seq->cmd[i].wait_ms, NSEC_PER_MSEC);
		}
	}
	return 0;
}
