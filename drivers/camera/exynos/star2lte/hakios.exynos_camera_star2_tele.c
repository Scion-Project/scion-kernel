#define HAKIOS_SOC_FIXED
/*
 * hakios.exynos_camera_star2_tele.c: the telephoto camera (S5K3M3): its pins, power-up and -down, its boot probe (its
 * mode: hakios.exynos_camera_star2_mode.c). One file of the Galaxy S9+'s camera driver (original port by Anan Jaser):
 * hakios.exynos_camera_star2.c says what the driver does, hakios.exynos_camera_star2_internal.h what each file owns.
 */
#include <kern/clock.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <mach/mach_time.h>
#include <mach/mach_types.h>
#include <mach/vm_param.h>
#include <pexpert/pexpert.h>
#include <sys/hakios.exynos_hsi2c.h>
#include <sys/hakios.input.h>
#include <kern/locks.h>
#include <miscfs/devfs/devfs.h>
#include <sys/conf.h>
#include <sys/hakios.camera.h>
#include <sys/hakios.exynos9810_mem.h>
#include <sys/hakios.physmap.h>
#include <sys/systm.h>
#include <sys/uio.h>
#include <vm/vm_kern.h>
#include <sys/hakios.exynos_soc.h>
#include <sys/hakios.xnu.h>
#include <sys/sysctl.h>
#ifdef HAKIOS_DEVICE_IS_STAR2LTE
#include "hakios.dev_strict.h"
#include "hakios.exynos_gpio.h"
#include "hakios.exynos_camera_hw.h"
#include "hakios.exynos_camera_math.h"

#include "hakios.exynos_camera_star2_internal.h"

#define SUB_VDDD        7               /* the telephoto's */
#define SUB_VDDIO       8
#define SUB_VDDA        9
#define SUB_VDDAF       10

/*
 * ---- Star2's telephoto camera (S5K3M3): its supplies, its pins, its setfile (the head of this file says from where) ----
 */
#define TELE_RESET_PIN          7               /* gpg2-7 */
#define GPC0_TELE_MASK          0x00ff0000u     /* gpc0-4 SCL, gpc0-5 SDA: the tele sensor's bus */
#define GPC0_TELE_PUD           0x00330000u     /* hsi2c2-bus: pin-pud 3 on both */
#define S5K3M3_MODEL            0x30D3          /* (what a 3M3 is expected to say; Apollo's driver never checks it) */

static bool tele_mapped;
static uint32_t tele_rev;
uint32_t tele_tp;                /* cam_s9_tele_tp: the sensor's test pattern instead of its picture */

static void
tele_pins_look(const char *when)
{
	say("exynos_camera: tele: %s: gpc0-4/5 (its bus) CON %x DAT %x PUD %x; MCLK0 gpc1-4 CON %x DAT %u; reset gpg2-7 CON %x "
	    "DAT %u\n", when, (rd(peric1 + GPC0, 0) >> 16) & 0xff, (rd(peric1 + GPC0, 4) >> 4) & 3,
	    (rd(peric1 + GPC0, 8) >> 16) & 0xff, (rd(peric1 + GPC1, 0) >> (4 * REAR_MCLK_PIN)) & 0xf,
	    (rd(peric1 + GPC1, 4) >> REAR_MCLK_PIN) & 1, (rd(peric0 + GPG2, 0) >> (4 * TELE_RESET_PIN)) & 0xf,
	    (rd(peric0 + GPG2, 4) >> TELE_RESET_PIN) & 1);
}

/*
 * The power-down, in Apollo's GPIO_SCENARIO_OFF order (fimc-is-device-module-3m3.c, less the OIS this driver never
 * powers for the tele); only what this run switched on goes off (ldo_off, buck2_off), CIS_CLK0 back as found
 */
void
tele_down(void)
{
	(void)hakios_exynos_gpio_out(GPIO_PERIC0_PA + GPG2, TELE_RESET_PIN, false);
	ldo_off(SUB_VDDAF);
	spin_us(10);
	/* "off_i2c" (hsi2c2-bus-in): the two pins inputs, no pull */
	(void)hakios_exynos_gpio_field(GPIO_PERIC1_PA + GPC0, 0, GPC0_TELE_MASK, 0);
	(void)hakios_exynos_gpio_field(GPIO_PERIC1_PA + GPC0, 8, GPC0_TELE_MASK, 0);
	ldo_off(SUB_VDDIO);
	ldo_off(SUB_VDDA);
	ldo_off(SUB_VDDD);
	(void)hakios_exynos_gpio_out(GPIO_PERIC1_PA + GPC1, REAR_MCLK_PIN, false);
	buck2_off();
	clock0_off();
	powered = false;
	say("exynos_camera: tele: powered down: the reset and MCLK0 low, the bus pins inputs, VDDAF/VDDIO/VDDA/VDDD_SUB and "
	    "BUCK2 %s; CIS_CLK0 as found\n", (mine[SUB_VDDAF] || mine[SUB_VDDIO] || mine[SUB_VDDA] || mine[SUB_VDDD] ||
	    buck2_mine) ? "NOT ALL OFF (a write failed)" : "back as found");
}

/* the telephoto up in Apollo's order and its model ID read; false (and powered down) if anything does not answer */
bool
tele_up(void)
{
	static const uint32_t rails[] = { SUB_VDDA, SUB_VDDD, SUB_VDDAF, SUB_VDDIO };
	uint8_t model[2] = { 0 }, rev = 0, frames = 0;
	uint32_t error, id;

	if (broken) {
		say("exynos_camera: tele: not powered: a write to the S2MPB02 did not read back earlier in this run\n");
		return false;
	}
	if (!tele_mapped) {
		if (!hakios_hsi2c_map(&tele_bus, say)) {
			say("exynos_camera: tele: its bus (hsi2c@10880000) could not be mapped\n");
			return false;
		}
		tele_mapped = true;
	}
	tele_pins_look("as found");
	for (uint32_t k = 0; k < sizeof(rails) / sizeof(rails[0]); k++) {
		uint32_t i = rails[k];

		if ((found[i] & LDO_ON) && (found[i] & LDO_VSEL) != ldos[i].vsel) {
			say("exynos_camera: tele: %s is on at another voltage (%#x, Apollo's %#x): someone else has it; nothing "
			    "written\n", ldos[i].name, found[i], ldos[i].vsel);
			return false;
		}
	}
	if ((b2ctrl1_found & BUCK_ON) != 0 && ((b2ctrl1_found & BUCK_ON) != BUCK_ON || b2ctrl2_found != BUCK2_VSEL)) {
		say("exynos_camera: tele: BUCK2 is on in another mode or at another voltage (%#x, %#x): someone else has it; "
		    "nothing written\n", b2ctrl1_found, b2ctrl2_found);
		return false;
	}
	say("exynos_camera: tele: S2MPB02 as found: BUCK2 %#x (voltage %#x), LDO11 VDDA %#x, LDO3 VDDD %#x, LDO12 VDDAF %#x, "
	    "LDO7 VDDIO %#x; the OIS is not powered (its bus is the wide camera's lens bus)\n", b2ctrl1_found, b2ctrl2_found,
	    found[SUB_VDDA], found[SUB_VDDD], found[SUB_VDDAF], found[SUB_VDDIO]);
	powered = true;
	(void)hakios_exynos_gpio_out(GPIO_PERIC0_PA + GPG2, TELE_RESET_PIN, false);
	if (!buck2_on()) {
		goto fail;
	}
	spin_us(200);
	if (!ldo_on(SUB_VDDA) || !ldo_on(SUB_VDDD) || !ldo_on(SUB_VDDAF)) {
		goto fail;
	}
	delay_for_interval(2, NSEC_PER_MSEC);           /* VDDAF_2.8V_SUB's 2000 us */
	if (!ldo_on(SUB_VDDIO)) {
		goto fail;
	}
	spin_us(100);
	/* "on_i2c" (hsi2c2-bus): the bus's clocks, the pins to function 2, their pull-ups (pud 3); 10 us */
	hakios_hsi2c_power(&tele_bus);
	(void)hakios_exynos_gpio_field(GPIO_PERIC1_PA + GPC0, 8, GPC0_TELE_MASK, GPC0_TELE_PUD);
	hakios_hsi2c_reset(&tele_bus);
	spin_us(10);
	/* "pin" function 2: fimc_is_mclk0_fn, with CIS_CLK0 at 26 MHz behind it (the wide camera's MCLK too) */
	clock0_on();
	(void)hakios_exynos_gpio_function(GPIO_PERIC1_PA + GPC1, REAR_MCLK_PIN, 2);
	/* the reset high, 8 ms ("10ms delay is needed for I2C communication of the AK7371 actuator") */
	(void)hakios_exynos_gpio_out(GPIO_PERIC0_PA + GPG2, TELE_RESET_PIN, true);
	delay_for_interval(8, NSEC_PER_MSEC);
	tele_pins_look("powered");
	error = sensor_get(0x0000, model, 2);
	if (error != 0) {
		say("exynos_camera: tele: the S5K3M3 does not answer at %#x (%#x): 20 ms more, and again\n", tele_addr, error);
		delay_for_interval(20, NSEC_PER_MSEC);
		error = sensor_get(0x0000, model, 2);
	}
	if (error != 0) {
		say("exynos_camera: tele: THE S5K3M3 DOES NOT ANSWER at %#x (%#x)\n", tele_addr, error);
		rear_bus_look(&tele_bus);
		goto fail;
	}
	id = (uint32_t)(model[0] << 8) | model[1];
	if (id == 0 || id == 0xffff) {
		say("exynos_camera: tele: model ID %#06x: nobody real answered\n", id);
		goto fail;
	}
	(void)sensor_get(0x0002, &rev, 1);
	(void)sensor_get(0x0005, &frames, 1);
	tele_rev = rev;
	say("exynos_camera: tele: THE S5K3M3 ANSWERS: model ID %#06x%s, revision %#x (setfile A, as Apollo's star2 tree "
	    "says), frame count %u\n", id, id == S5K3M3_MODEL ? "" : " (NOT 0x30d3, which a 3M3 is expected to say: used all "
	    "the same)", rev, frames);
	return true;
fail:
	tele_down();
	return false;
}

/*
 * cam_s9_tele_probe=1: the telephoto powered up at the start exactly as its stream does it (tele_up()), its model ID and
 * revision read, and powered down again (tele_down()). One that does not answer is not offered for the run
 */
void
tele_boot_probe(void)
{
	if (!tele_probe || tele_broken) {
		return;
	}
	say("exynos_camera: tele: the start's probe: powered up as the stream would, the ID read, powered down\n");
	cur = &paths[TELE];
	if (tele_up()) {
		tele_down();
		if (cam_tele) {
			tele_state = 2;
		}
	} else {
		tele_broken = true;
		tele_state = 0;
		say("exynos_camera: tele: THE START'S PROBE FAILED (the lines above): the telephoto is not offered this run "
		    "(kern.hakios.camera_tele = 0)\n");
	}
	cur = &paths[FRONT];
}

#endif /* HAKIOS_DEVICE_IS_STAR2LTE */
