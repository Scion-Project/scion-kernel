#define HAKIOS_SOC_FIXED
/*
 * hakios.ssp_screen.c: the hub told when the screen goes off and comes on (shub_lcd=; hakios.ssp_lcd.h has the
 * rules).
 * Part of the sensor hub's driver; hakios.ssp.c's head comment says what it does and why.
 */
#include <kern/clock.h>
#include <kern/locks.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <mach/mach_time.h>
#include <mach/mach_types.h>
#include <pexpert/pexpert.h>
#include <sys/conf.h>
#include <sys/param.h>
#include <sys/errno.h>
#include <sys/hakios.exynos_acpm.h>
#include <sys/hakios.exynos_spi.h>
#include <sys/hakios.input.h>
#include <sys/hakios.sensors.h>
#include <sys/proc.h>
#include <sys/sysctl.h>
#include <sys/systm.h>
#include <sys/uio.h>
#include <sys/vnode.h>          /* IO_NDELAY */
#include <sys/fcntl.h>
#include <miscfs/devfs/devfs.h>
#include <sys/hakios.exynos_soc.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include "hakios.dev_strict.h"
#include "hakios.exynos_gpio.h"
#include "hakios.ssp_internal.h"

/*
 * shub_lcd= (hakios.ssp_lcd.h has the rules; 0, or none: nothing): the hub told when the screen goes off and comes on.
 * hakios_ssp_screen() only stamps the time, from any thread; the hub thread sends on its next turn.
 */
uint32_t lcd_mode, lcd_off_ms = SLCD_OFF_MS_DEFAULT, lcd_keep = SLCD_KEEP_DEFAULT;
static volatile uint64_t lcd_off_at_ns;         /* when the screen went off (0: it is on) */
static struct slcd lcd;                         /* the hub thread's */
static uint32_t lcd_n_sleep, lcd_n_wake, lcd_n_refused;

void hakios_ssp_screen(bool on);        /* (declared for callers in the iOS 27 fork's sys/hakios.sensors.h) */

void
hakios_ssp_screen(bool on)
{
	uint64_t ns = on ? 0 : now_ns();

	__atomic_store_n(&lcd_off_at_ns, on || ns != 0 ? ns : 1, __ATOMIC_RELEASE);
}

/* shub_lcd=2, the hub thread: the enabled sensors outside shub_off_keep= slower while the hub is told SLEEP, their own
 * period again (what user space asked for, or the boot's) once it is told WAKEUP */
static void
lcd_rates(bool off)
{
	for (uint8_t id = 0; id < 32 && id < SSP_SENSORS; id++) {
		uint32_t own, slow;
		uint8_t b[10] = { id };

		if (!(want_sensors & (1u << id)) || !(ssp.enabled & (1ull << id))) {
			continue;
		}
		lck_mtx_lock(&shub_lock);
		own = rates_made ? rate_ms[id] : HAKIOS_SENSOR_RATE_BOOT;
		lck_mtx_unlock(&shub_lock);
		own = own == HAKIOS_SENSOR_RATE_BOOT ? boot_ms(id) : own;
		slow = slcd_off_period(lcd_mode, id, lcd_keep, own, lcd_off_ms);
		if (slow == own) {
			continue;
		}
		shub_put32(b + 1, off ? slow : own);
		say("shub: the screen %s: sensor %u every %u ms (%s %u): %s\n", off ? "off" : "on", id, off ? slow : own,
		    off ? "its own is" : "it was", off ? own : slow,
		    ssp_cmd(SSP_CHANGE_DELAY, SSP_AP2HUB_WRITE, 0, b, sizeof(b)) ? "taken" : "NOT taken");
	}
}

/* shub_lcd=, every turn of the hub thread */
void
lcd_turn(void)
{
	uint64_t off_at = __atomic_load_n(&lcd_off_at_ns, __ATOMIC_ACQUIRE), now = now_ns();
	uint8_t msg = slcd_step(&lcd, lcd_mode, off_at != 0, off_at != 0 && now > off_at ? (now - off_at) / NSEC_PER_MSEC : 0,
	    now / NSEC_PER_MSEC);
	bool taken;

	if (msg == 0) {
		return;
	}
	taken = ssp_cmd(msg, SSP_AP2HUB_WRITE, 0, NULL, 0);
	slcd_result(&lcd, msg, taken, now / NSEC_PER_MSEC);
	if (!taken) {
		lcd_n_refused++;
	} else if (msg == SLCD_MSG_SLEEP) {
		lcd_n_sleep++;
	} else {
		lcd_n_wake++;
	}
	say("shub: the screen %s: %s %s (%u SLEEP, %u WAKEUP, %u not taken)\n", msg == SLCD_MSG_SLEEP ? "off" : "on",
	    msg == SLCD_MSG_SLEEP ? "SLEEP" : "WAKEUP", taken ? "taken" : "NOT taken", lcd_n_sleep, lcd_n_wake, lcd_n_refused);
	if (taken && lcd_mode >= 2) {
		lcd_rates(msg == SLCD_MSG_SLEEP);
	}
}
