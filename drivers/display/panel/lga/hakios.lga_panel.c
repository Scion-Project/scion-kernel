/* SPDX-License-Identifier: MIT-0 */
/*
 * The Pixel 10's panel (frankel: Google's "flea" or "fleb", 1080 x 2424, command mode, DSC) as iOS's brightness and as
 * the display core's panel (hakios.disp_core.h: asleep or awake, 60 or 120 Hz), over the command interface of the DSI
 * host the boot loader left running (hakios.lga_panel_dsi.c). The boot loader initialises the panel and Google's own
 * kernel does not send its init sequence again ("smooth hand-off": docs/pixel10-bringup.md), so neither does this: it
 * reads who the panel is, and sends only the commands of hakios.lga_panel.h's list, from the tables of
 * hakios.gs_panels.h:
 *
 *   brightness  a level of 0-255 becomes a DCS 0x51 with a DBV inside the panel's normal range, read back with 0x52 for
 *               the first few. High brightness mode is never entered.
 *   sleep       display off and sleep in; sleep out and display on, with the panel's waits, then the brightness and the
 *               rate it had (a panel is not relied on to keep them across sleep). The panel's rails and its reset line
 *               are not touched: the panel sleeps powered.
 *   rate        the panel's own commands for 60 and 120 Hz: 120 once the panel has answered. Only for a panel that is
 *               known and a revision whose commands are all here (hakios.gs_panels.h: hz_more_rev); any other stays at
 *               the rate the boot loader left (60), which the display core measures either way.
 *
 * On by default on the phone (hakios.lga_board.h), nowhere else unless lga_panel_dsi= says where a DSI host is.
 *
 *   lga_panel=0   off: the DSI host is not mapped.
 *   lga_panel=1   read only: the DSI host's identity and state, the panel's power mode (DCS 0x0A), its identity (0xDA,
 *                 0xDB, 0xDC: the build code gives the revision, as Google's driver decodes it) and the brightness the
 *                 boot loader set (0x52). Nothing is written but the DSI host's command FIFO for those reads.
 *   lga_panel=2   (the default) the same, then the brightness, the sleep and the rate as above.
 *   lga_panel_kind=1 flea, =2 fleb: which panel, whatever it answers. Without it the panel is asked (its compression
 *                 parameters differ: lga_panel_kind_of_pps); one that does not say gets only DBVs inside the normal range
 *                 of both panels, at every revision (184-3427), the longer of the two panels' waits, and no rate.
 *   lga_panel_brightness=N   the level set once the panel has answered.
 *   lga_panel_hz=60|120|0     the rate set once the panel has answered (120 when not given; 0: none, the boot loader's stays).
 *   lga_panel_dsi=BASE        the DSI host elsewhere (a QEMU test with RAM there).
 *
 * Nothing is written unless the panel answers a read of its power mode with "sleep out, display on" (bits 4 and 2).
 * Status: written and host-tested (tools/lga-panel-test.sh); NOT run on a Pixel 10.
 */

#include <stdbool.h>
#include <stdint.h>
#include <kern/locks.h>
#include <kern/startup.h>
#include <kern/thread_call.h>
#include <pexpert/pexpert.h>
#include <sys/errno.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include "hakios.disp_core.h"
#include "hakios.lga_board.h"
#include "hakios.lga_panel_internal.h"

extern int hakios_panel_register(const char *name, int (*set)(int level));      /* hakios.backlight.cpp */

#define PM_AWAKE                0x14    /* DCS 0x0A: bit 4 sleep out, bit 2 display on */
#define READBACK_LOGGED         4
#define MODE_READ_ONLY          1
#define MODE_DRIVE              2

LCK_GRP_DECLARE(lga_panel_grp, "lga_panel");
LCK_MTX_DECLARE(lga_panel_mtx, &lga_panel_grp);

static uint32_t mode = MODE_DRIVE;      /* lga_panel= */
static int kind = LGA_PANEL_EITHER;
static uint8_t rev = GS_REV_UNKNOWN;
static int start_level = -1;
static uint32_t start_hz = 120;         /* lga_panel_hz= */
static uint32_t sets, wakes;
static thread_call_t probe_call;
/* what the panel was last told, to tell it again after sleep. Under the lock. */
static bool awake;
static bool dbv_told;
static uint16_t dbv_now;
static uint32_t hz_told;                /* 0: no rate was sent, the panel is at the boot loader's */

static const char *
panel_name(void)
{
	return kind == LGA_PANEL_EITHER ? "flea/fleb" : gs_panels[kind].name;
}

/* held: the lock. DCS 0x51 with a DBV the range allows */
static int
send_dbv(uint16_t dbv)
{
	uint8_t cmd[3];
	uint16_t lo, hi;

	lga_panel_range(kind, rev, &lo, &hi);
	if (dbv < lo || dbv > hi) {
		return EINVAL;
	}
	lga_panel_brightness_cmd(dbv, cmd);
	return lga_dsi_send(cmd, sizeof(cmd));
}

/* held: the lock. The rate's commands, if this panel at this revision has them all */
static int
send_hz(uint32_t hz)
{
	const struct gs_panel_seq *seq = lga_panel_hz_seq(kind, rev, hz);

	return seq != NULL ? lga_dsi_send_seq(seq) : ENOTSUP;
}

/* iOS's brightness (hakios.backlight.cpp). A level set while the panel sleeps is the one it wakes with. */
static int
panel_set(int level)
{
	uint16_t dbv = lga_panel_dbv(kind, rev, level);
	uint8_t b[2] = { 0, 0 };
	uint32_t n;
	int error = 0;

	lck_mtx_lock(&lga_panel_mtx);
	if (awake) {
		error = send_dbv(dbv);
	}
	if (error == 0) {
		dbv_now = dbv;
		dbv_told = true;
	}
	if (error == 0 && awake && sets < READBACK_LOGGED) {
		int r = lga_dsi_read(GS_DCS_GET_BRIGHTNESS, b, 2, &n);
		say("lga_panel: level %d -> DBV %u (0x51 %02x %02x); read back %s %u\n", level, dbv, dbv >> 8, dbv & 0xFF,
		    r == 0 && n == 2 ? "DBV" : "nothing,", r == 0 && n == 2 ? lga_panel_dbv_of_reply(b) : (unsigned)r);
	} else if (error != 0) {
		say("lga_panel: level %d -> DBV %u: not sent (%d)\n", level, dbv, error);
	}
	sets++;
	lck_mtx_unlock(&lga_panel_mtx);
	return error;
}

/* the display core's: the panel's refresh rate */
static int
panel_set_hz(void *ctx __unused, uint32_t hz)
{
	int error;

	lck_mtx_lock(&lga_panel_mtx);
	if (lga_panel_hz_seq(kind, rev, hz) == NULL) {
		error = ENOTSUP;
	} else if (!awake) {
		error = 0;                      /* sent when it wakes */
	} else {
		error = send_hz(hz);
	}
	if (error == 0) {
		hz_told = hz;
	}
	lck_mtx_unlock(&lga_panel_mtx);
	say("lga_panel: %s, revision %s: %u Hz %s (%d)\n", panel_name(), lga_panel_rev_name(rev), hz,
	    error == 0 ? "set" : error == ENOTSUP ? "is not a rate this driver can set on it" : "not set", error);
	return error;
}

/* the display core's: the panel asleep, or awake and showing as it was */
static int
panel_power(void *ctx __unused, bool on)
{
	uint8_t pm = 0;
	uint32_t n = 0;
	int error = 0, again = 0;

	lck_mtx_lock(&lga_panel_mtx);
	if (on != awake) {
		error = lga_dsi_send_seq(lga_panel_power_seq(kind, on));
		if (error == 0) {
			awake = on;
		}
		if (error == 0 && on) {
			if (hz_told != 0) {
				again = send_hz(hz_told);
			}
			if (again == 0 && dbv_told) {
				again = send_dbv(dbv_now);
			}
		}
		if (wakes < READBACK_LOGGED) {
			int r = lga_dsi_read(GS_DCS_GET_POWER_MODE, &pm, 1, &n);
			say("lga_panel: %s: %s (%d); power mode now %x%s; rate and brightness told again: %s (%d)\n", on ? "wake" : "sleep",
			    error == 0 ? "sent" : "not sent", error, pm, r == 0 && n == 1 ? "" : " (not read)",
			    !on || error != 0 ? "not due" : again == 0 ? "yes" : "no", again);
			wakes++;
		}
	}
	lck_mtx_unlock(&lga_panel_mtx);
	return error;
}

static const struct hakios_disp_panel_ops panel_ops = {
	.name = "lga-panel",
	.power = panel_power,
	.set_hz = panel_set_hz,
};

/* held: the lock. Which panel, unless lga_panel_kind= said: by the parameters its frames are compressed with */
static void
ask_kind(void)
{
	uint8_t pps[LGA_PANEL_PPS_BYTES] = { 0 };
	uint32_t n = 0;
	int error;

	if (kind != LGA_PANEL_EITHER) {
		return;
	}
	error = lga_dsi_read(GS_DCS_GET_PPS, pps, sizeof(pps), &n);
	kind = error == 0 ? lga_panel_kind_of_pps(pps, n) : LGA_PANEL_EITHER;
	say("lga_panel: compression parameters: %u bytes (%d), picture %u x %u, slices %u x %u: %s\n", n, error, pps[8] << 8 | pps[9],
	    pps[6] << 8 | pps[7], pps[12] << 8 | pps[13], pps[10] << 8 | pps[11], panel_name());
}

/* held: the lock. Who the panel is and how it stands; reads only. Is it awake and showing? */
static bool
ask(void)
{
	uint8_t pm = 0, id[3] = { 0, 0, 0 }, br[2] = { 0, 0 };
	uint32_t n;
	int error;
	uint16_t lo, hi;

	say("lga_panel: DSI host: id %x version %x mode status %x core status %x\n", lga_dsi_reg(LGA_DSI_CORE_ID),
	    lga_dsi_reg(LGA_DSI_VERSION), lga_dsi_reg(LGA_DSI_MODE_STATUS), lga_dsi_reg(LGA_DSI_CORE_STATUS));
	error = lga_dsi_read(GS_DCS_GET_POWER_MODE, &pm, 1, &n);
	if (error != 0 || n < 1) {
		say("lga_panel: the panel did not answer its power mode (%d): nothing more is sent\n", error);
		return false;
	}
	for (int i = 0; i < 3; i++) {
		if (lga_dsi_read((uint8_t)(GS_DCS_EXTINFO_0 + i), &id[i], 1, &n) != 0) {
			id[i] = 0;
		}
	}
	rev = lga_panel_rev(id[1]);
	ask_kind();
	error = lga_dsi_read(GS_DCS_GET_BRIGHTNESS, br, 2, &n);
	lga_panel_range(kind, rev, &lo, &hi);
	say("lga_panel: power mode %x; extinfo %02x%02x%02x, build code %x: revision %s; panel %s; DBV now %u%s; range %u-%u\n",
	    pm, id[0], id[1], id[2], id[1], lga_panel_rev_name(rev), panel_name(),
	    error == 0 && n == 2 ? lga_panel_dbv_of_reply(br) : 0, error == 0 && n == 2 ? "" : " (not read)", lo, hi);
	awake = (pm & PM_AWAKE) == PM_AWAKE;
	if (!awake) {
		say("lga_panel: the panel is not awake (sleep out and display on): nothing is sent to it\n");
	}
	return awake;
}

/* the panel answered: its brightness is iOS's from now on, its sleep and its rate the display core's */
static void
take(void)
{
	if (hakios_panel_register(kind == GS_PANEL_FLEB ? "lga:fleb" : kind == GS_PANEL_FLEA ? "lga:flea" : "lga:flea/fleb",
	    panel_set) != 0) {
		say("lga_panel: another panel driver holds the brightness\n");
	} else if (start_level >= 0) {
		(void)panel_set(start_level > 255 ? 255 : start_level);
	}
	if (hakios_disp_panel_register(&panel_ops, NULL) != 0) {
		say("lga_panel: another panel driver is the display core's\n");
	} else if (start_hz != 0) {
		/* through the core, which then paces frames at the new rate */
		(void)hakios_disp_set_hz(start_hz);
	}
}

static void
probe(thread_call_param_t a __unused, thread_call_param_t b __unused)
{
	bool answers;

	lck_mtx_lock(&lga_panel_mtx);
	answers = ask();
	lck_mtx_unlock(&lga_panel_mtx);
	if (answers && mode < MODE_DRIVE) {
		say("lga_panel: read only (lga_panel=1): brightness, sleep and rate not taken\n");
	} else if (answers) {
		take();
	}
	hakios_disp_panel_settled();
}

__startup_func
static void
lga_panel_init(void)
{
	uint64_t base = LGA_DSI0_PA;
	uint32_t k = 0, level;
	bool elsewhere;

	PE_parse_boot_argn("lga_panel", &mode, sizeof(mode));
	elsewhere = PE_parse_boot_argn("lga_panel_dsi", &base, sizeof(base));
	if (mode == 0 || (!elsewhere && !lga_board_is_phone())) {
		return;
	}
	if (PE_parse_boot_argn("lga_panel_kind", &k, sizeof(k)) && (k == 1 || k == 2)) {
		kind = (int)k - 1;
	}
	if (PE_parse_boot_argn("lga_panel_brightness", &level, sizeof(level))) {
		start_level = (int)level;
	}
	PE_parse_boot_argn("lga_panel_hz", &start_hz, sizeof(start_hz));
	if (lga_dsi_map(base) != 0) {
		say("lga_panel: no mapping of %llx: nothing started\n", base);
		return;
	}
	hakios_disp_panel_coming();
	probe_call = thread_call_allocate(probe, NULL);
	thread_call_enter(probe_call);
}
STARTUP(EARLY_BOOT, STARTUP_RANK_LAST, lga_panel_init);
