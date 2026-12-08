/* SPDX-License-Identifier: MIT-0 */
/*
 * The Pixel 10's panel (frankel: Google's "flea" or "fleb", 1080 x 2424, command mode, DSC) as iOS's brightness, over the
 * command interface of the DSI host the boot loader left running. The boot loader initialises the panel and Google's own
 * kernel does not send its init sequence again ("smooth hand-off": docs/pixel10-bringup.md), so neither does this: it only
 * reads who the panel is and sets its brightness.
 *
 *   lga_panel=1   read only: the DSI host's identity and state, the panel's power mode (DCS 0x0A), its identity (0xDA,
 *                 0xDB, 0xDC: the build code gives the revision, as Google's driver decodes it) and the brightness the
 *                 boot loader set (0x52). Nothing is written but the DSI host's command FIFO for those reads.
 *   lga_panel=2   the same, then registers as the panel's brightness (hakios_panel_register): a level of 0-255 becomes a
 *                 DCS 0x51 with a DBV inside the panel's normal range (hakios.lga_panel.h), read back with 0x52 for the
 *                 first few. High brightness mode is never entered, the pixels are never turned off, nothing else is sent.
 *   lga_panel_kind=1 flea, =2 fleb: which panel (the boot loader's device tree knows; this does not read it). Without it, only
 *                 DBVs inside the normal range of both panels, at every revision, are sent (184-3427).
 *   lga_panel_brightness=N   with lga_panel=2, the level set once the panel has answered.
 *   lga_panel_dsi=BASE        the DSI host elsewhere (a QEMU test with RAM there).
 *
 * Nothing is written unless the panel answers a read of its power mode with "sleep out, display on" (bits 4 and 2). Built into
 * the Pixel 10's kernel alone (CONFIG_HAKIOS_LGA_PANEL, default n), off unless lga_panel= asks. Status: written and host-tested
 * (tools/lga-panel-test.sh); NOT run on a Pixel 10. The facts and their sources are in hakios.lga_panel.h and
 * hakios.gs_panels.h.
 */

#include <stdint.h>
#include <kern/clock.h>
#include <kern/locks.h>
#include <kern/startup.h>
#include <kern/thread_call.h>
#include <mach/mach_time.h>
#include <machine/machine_routines.h>
#include <pexpert/pexpert.h>
#include <sys/errno.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include "hakios.lga_panel.h"

extern int hakios_panel_register(const char *name, int (*set)(int level));      /* hakios.backlight.cpp */

#define CRI_TIMEOUT_US          25000
#define READ_TIMEOUT_US         50000
#define PM_AWAKE                0x14    /* DCS 0x0A: bit 4 sleep out, bit 2 display on */
#define READBACK_LOGGED         4

LCK_GRP_DECLARE(lga_panel_grp, "lga_panel");
LCK_MTX_DECLARE(lga_panel_mtx, &lga_panel_grp);

static vm_offset_t dsi;
static uint32_t mode;                   /* lga_panel= */
static int kind = LGA_PANEL_EITHER;
static uint8_t rev = GS_REV_UNKNOWN;
static int start_level = -1;
static uint32_t sets;
static thread_call_t probe_call;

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

/* a DCS read of up to `want` bytes (1 or 2); 0 and *n bytes in out, or an errno */
static int
dcs_read(uint8_t dcs, uint8_t *out, uint32_t want, uint32_t *n)
{
	uint32_t hdr;

	*n = 0;
	if (dcs != 0x0A && dcs != GS_DCS_EXTINFO_0 && dcs != GS_DCS_EXTINFO_1 && dcs != GS_DCS_EXTINFO_2 &&
	    dcs != GS_DCS_GET_BRIGHTNESS) {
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

/* the one write: DCS 0x51 with a DBV the range allows */
static int
set_dbv(uint16_t dbv)
{
	uint8_t cmd[3];
	uint32_t words[1];
	uint16_t lo, hi;

	lga_panel_range(kind, rev, &lo, &hi);
	if (dbv < lo || dbv > hi) {
		return EINVAL;
	}
	lga_panel_brightness_cmd(dbv, cmd);
	if (lga_cri_words(cmd, sizeof(cmd), words, 1) != 1) {
		return EINVAL;
	}
	if (wait_status(LGA_DSI_CRI_BUSY, 0, CRI_TIMEOUT_US) != 0) {
		return EBUSY;
	}
	wr(LGA_DSI_CRI_TX_PLD, words[0]);
	wr(LGA_DSI_CRI_TX_HDR, lga_cri_long(DSI_DT_DCS_LONG_WRITE, sizeof(cmd), 1));
	return wait_status(LGA_DSI_CRI_BUSY, 0, CRI_TIMEOUT_US) == 0 ? 0 : EBUSY;
}

static int
panel_set(int level)
{
	uint16_t dbv = lga_panel_dbv(kind, rev, level);
	uint8_t b[2] = { 0, 0 };
	uint32_t n;
	int error;

	lck_mtx_lock(&lga_panel_mtx);
	error = set_dbv(dbv);
	if (error == 0 && sets < READBACK_LOGGED) {
		int r = dcs_read(GS_DCS_GET_BRIGHTNESS, b, 2, &n);
		say("lga_panel: level %d -> DBV %u (0x51 %02x %02x); read back %s %u\n", level, dbv, dbv >> 8, dbv & 0xFF,
		    r == 0 && n == 2 ? "DBV" : "nothing,", r == 0 && n == 2 ? lga_panel_dbv_of_reply(b) : (unsigned)r);
	} else if (error != 0) {
		say("lga_panel: level %d -> DBV %u: not sent (%d)\n", level, dbv, error);
	}
	sets++;
	lck_mtx_unlock(&lga_panel_mtx);
	return error;
}

static void
probe(thread_call_param_t a __unused, thread_call_param_t b __unused)
{
	uint8_t pm = 0, id[3] = { 0, 0, 0 }, br[2] = { 0, 0 };
	uint32_t n;
	int error;
	uint16_t lo, hi;

	lck_mtx_lock(&lga_panel_mtx);
	say("lga_panel: DSI host: id %x version %x mode status %x core status %x\n", rd(LGA_DSI_CORE_ID), rd(LGA_DSI_VERSION),
	    rd(LGA_DSI_MODE_STATUS), rd(LGA_DSI_CORE_STATUS));
	error = dcs_read(0x0A, &pm, 1, &n);
	if (error != 0 || n < 1) {
		say("lga_panel: the panel did not answer its power mode (%d): nothing more is sent\n", error);
		lck_mtx_unlock(&lga_panel_mtx);
		return;
	}
	for (int i = 0; i < 3; i++) {
		if (dcs_read((uint8_t)(GS_DCS_EXTINFO_0 + i), &id[i], 1, &n) != 0) {
			id[i] = 0;
		}
	}
	rev = lga_panel_rev(id[1]);
	error = dcs_read(GS_DCS_GET_BRIGHTNESS, br, 2, &n);
	lga_panel_range(kind, rev, &lo, &hi);
	say("lga_panel: power mode %x; extinfo %02x%02x%02x, build code %x: revision %s; panel %s; DBV now %u%s; range %u-%u\n",
	    pm, id[0], id[1], id[2], id[1], lga_panel_rev_name(rev),
	    kind == LGA_PANEL_EITHER ? "flea or fleb (lga_panel_kind= not given)" : gs_panels[kind].name,
	    error == 0 && n == 2 ? lga_panel_dbv_of_reply(br) : 0, error == 0 && n == 2 ? "" : " (not read)", lo, hi);
	lck_mtx_unlock(&lga_panel_mtx);
	if ((pm & PM_AWAKE) != PM_AWAKE) {
		say("lga_panel: the panel is not awake (sleep out and display on): no brightness is sent\n");
		return;
	}
	if (mode < 2) {
		say("lga_panel: read only (lga_panel=1): brightness not taken\n");
		return;
	}
	if (hakios_panel_register(kind == GS_PANEL_FLEB ? "lga:fleb" : kind == GS_PANEL_FLEA ? "lga:flea" : "lga:flea/fleb",
	    panel_set) != 0) {
		say("lga_panel: another panel driver holds the brightness\n");
		return;
	}
	if (start_level >= 0) {
		(void)panel_set(start_level > 255 ? 255 : start_level);
	}
}

__startup_func
static void
lga_panel_init(void)
{
	uint64_t base = LGA_DSI0_PA;
	uint32_t k = 0, level;

	if (!PE_parse_boot_argn("lga_panel", &mode, sizeof(mode)) || mode == 0) {
		return;
	}
	PE_parse_boot_argn("lga_panel_dsi", &base, sizeof(base));
	if (PE_parse_boot_argn("lga_panel_kind", &k, sizeof(k)) && (k == 1 || k == 2)) {
		kind = (int)k - 1;
	}
	if (PE_parse_boot_argn("lga_panel_brightness", &level, sizeof(level))) {
		start_level = (int)level;
	}
	dsi = ml_io_map((vm_offset_t)base, LGA_DSI_SIZE);
	if (dsi == 0) {
		say("lga_panel: no mapping of %llx: nothing started\n", base);
		return;
	}
	probe_call = thread_call_allocate(probe, NULL);
	thread_call_enter(probe_call);
}
STARTUP(EARLY_BOOT, STARTUP_RANK_LAST, lga_panel_init);
