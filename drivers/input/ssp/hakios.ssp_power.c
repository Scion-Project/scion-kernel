#define HAKIOS_SOC_FIXED
/*
 * hakios.ssp_power.c: the hub's power: the SoC's register windows, the hub's pins, CHUB's power domain and clocks,
 * LDO37, the chip's standby pin (look(), power_on(), power_off()).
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

struct hakios_exynos_spi bus = {
	.name = "shub-spi",
	.regs_pa = EXYNOS_CHUB_USI00_SPI_PA,                  /* spi@13AC0000: USI_CHUB00 */
	.usi_mode_pa = EXYNOS_CHUB_USI00_MODE_PA,              /* usi@13A13000, usi_00_chub */
	.cmu_pa = CMU_CHUB_PA, .cmu_size = 0x4000,
	.gates = { 0x2010, 0x2090, 0x20A8 }, .ngates = 3,
	.qch = 0x305C, .div = CHUB_USI00_DIV, .mux = CHUB_USI00_MUX,
	.div_ratio = 15, .ipclk_mhz = 355,
	.pins_pa = GPIO_CHUB_PA + BANK_GPH0,    /* gph0-0..3: function 2; -2 (MISO) pull-down */
	.pins_mask = 0xffffu, .pins_want = 0x2222u,
	.pud_mask = 0xffffu, .pud_want = 0x0100u,
	.fifo_bytes = 64,
	.mode = 3,                              /* CPOL 1, CPHA 1 */
};

vm_offset_t pmu, cmu_top, cmu_chub, gpio_chub, alive, peric0;
static uint32_t
pin_con(vm_offset_t gpio, uint32_t bank, unsigned pin)
{
	return (rd(gpio, bank) >> (4 * pin)) & 0xf;
}

uint32_t
pin_dat(vm_offset_t gpio, uint32_t bank, unsigned pin)
{
	return (rd(gpio, bank + 4) >> pin) & 1;
}

/*
 * The pins are changed through hakios.exynos_gpio.h (a bank by its physical address, under the bank's lock): a bank has
 * no set or clear register, and the standby's (GPG0 of PERIC0) is the Wi-Fi chip's power's and the iris camera's enable's
 * too. hakios_exynos_gpio_out() sets the level before it makes the pin an output, so it never drives the opposite level.
 * The mappings (gpio_chub, alive, peric0) are for reading the pins.
 */

bool
host_req(void)
{
	return pin_dat(alive, BANK_GPA1, PIN_HOST_REQ) != 0;
}

bool
mcu_resp(void)
{
	return pin_dat(gpio_chub, BANK_GPH0, PIN_MCU_RESP) != 0;
}

void
mcu_req(bool high)
{
	(void)hakios_exynos_gpio_set(GPIO_CHUB_PA + BANK_GPH0, PIN_MCU_REQ, high);
}

static void
look_pins(const char *when)
{
	say("shub: %s: gph0 CON %08x PUD %08x DAT %02x (SPI on -0..-3: CON [15:0] 2222); MCU_RESP gph0-4 function %x level "
	    "%u, MCU_REQ gph0-5 function %x level %u\n", when, rd(gpio_chub, BANK_GPH0), rd(gpio_chub, BANK_GPH0 + 8),
	    rd(gpio_chub, BANK_GPH0 + 4), pin_con(gpio_chub, BANK_GPH0, PIN_MCU_RESP), pin_dat(gpio_chub, BANK_GPH0,
	    PIN_MCU_RESP), pin_con(gpio_chub, BANK_GPH0, PIN_MCU_REQ), pin_dat(gpio_chub, BANK_GPH0, PIN_MCU_REQ));
	say("shub: %s: HOST_REQ gpa1-7 function %x level %u; AP_SLEEP gpa0-5 function %x level %u; SHUB_INT gpa4-0 function "
	    "%x level %u; NSTDBY gpg0-2 function %x level %u\n", when, pin_con(alive, BANK_GPA1, PIN_HOST_REQ),
	    pin_dat(alive, BANK_GPA1, PIN_HOST_REQ), pin_con(alive, BANK_GPA0, PIN_AP_SLEEP),
	    pin_dat(alive, BANK_GPA0, PIN_AP_SLEEP), pin_con(alive, BANK_GPA4, PIN_SHUB_INT),
	    pin_dat(alive, BANK_GPA4, PIN_SHUB_INT), pin_con(peric0, BANK_GPG0, PIN_NSTDBY),
	    pin_dat(peric0, BANK_GPG0, PIN_NSTDBY));
}

static bool
chub_clocked(void)
{
	uint32_t g = rd(cmu_top, TOP_CHUB_GATE);

	return (rd(pmu, CHUB_STATUS) & 0xf) == 0xf && (!(g & GATE_MANUAL) || (g & GATE_ON));
}

/* Read only. Returns false, having read nothing of CHUB, when its domain is off or not clocked. */
bool
look(void)
{
	uint32_t status = rd(pmu, CHUB_STATUS) & 0xf;
	uint8_t ldo = 0;
	int e;

	say("shub: 1: CHUB's power domain: CONFIGURATION %x STATUS %x (0xf: on); CMU_TOP's clock for CHUB's bus: mux %08x "
	    "divider %08x gate %08x\n", rd(pmu, CHUB_CONFIGURATION), status, rd(cmu_top, TOP_CHUB_MUX),
	    rd(cmu_top, TOP_CHUB_DIV), rd(cmu_top, TOP_CHUB_GATE));
	e = hakios_acpm_pmic_read(HAKIOS_ACPM_PMIC_PMIC, LDO37_CTRL, &ldo);
	say("shub: 1: the hub's supply, LDO37 (vdd_mcu_1p8): CTRL %02x%s\n", ldo, e ? " (not read: ACPM)" :
	    (ldo & LDO_ON) == LDO_ON ? " (on)" : " (off)");
	say("shub: 1: NSTDBY gpg0-2 function %x level %u; HOST_REQ gpa1-7 function %x level %u; AP_SLEEP gpa0-5 function %x "
	    "level %u\n", pin_con(peric0, BANK_GPG0, PIN_NSTDBY), pin_dat(peric0, BANK_GPG0, PIN_NSTDBY),
	    pin_con(alive, BANK_GPA1, PIN_HOST_REQ), pin_dat(alive, BANK_GPA1, PIN_HOST_REQ),
	    pin_con(alive, BANK_GPA0, PIN_AP_SLEEP), pin_dat(alive, BANK_GPA0, PIN_AP_SLEEP));
	if (!chub_clocked()) {
		say("shub: 1: CHUB is %s: nothing of it is read%s\n", status != 0xf ? "unpowered" : "not clocked by CMU_TOP",
		    status != 0xf ? " (shub_chub_on=1 lets step 2 power it)" : "");
		return false;
	}
	say("shub: 1: CMU_CHUB: bus user mux %08x, USI00 mux %08x divider %08x, GPIO Q-channel %08x\n",
	    rd(cmu_chub, CHUB_BUS_USER_MUX), rd(cmu_chub, CHUB_USI00_MUX), rd(cmu_chub, CHUB_USI00_DIV),
	    rd(cmu_chub, CHUB_GPIO_QCH));
	if (!hakios_exynos_spi_map(&bus, say)) {
		return false;
	}
	look_pins("1");
	return true;
}

/* The PMU's chub_on sequence (flexpmu_cal_local_exynos9810.h): domain on, then resets, clamps, sweeper in order. */
static bool
chub_power_on(void)
{
	static const struct { uint16_t off; uint8_t v; } seq[] = {
		{ 0x4b98, 1 }, { 0x4b38, 1 }, { 0x4c10, 1 }, { 0x4b54, 1 }, { 0x4c30, 0 }, { 0x4b54, 0 },
		{ 0x4b38, 0 }, { 0x4c10, 0 }, { 0x4c30, 1 },
	};
	uint64_t deadline = deadline_ms(100);

	wr(pmu, CHUB_CONFIGURATION, (rd(pmu, CHUB_CONFIGURATION) & ~0xfu) | 0xf);
	while ((rd(pmu, CHUB_STATUS) & 0xf) != 0xf) {
		if (mach_absolute_time() > deadline) {
			say("shub: 2: CHUB's domain did not come on (STATUS %x)\n", rd(pmu, CHUB_STATUS));
			return false;
		}
	}
	for (unsigned i = 0; i < sizeof(seq) / sizeof(seq[0]); i++) {
		/* the CM4's own reset (0x4b98) stays asserted: nothing runs on CHUB's core */
		if (seq[i].off == 0x4b98 && seq[i].v == 0) {
			continue;
		}
		wr(pmu, seq[i].off, (rd(pmu, seq[i].off) & ~1u) | seq[i].v);
		delay(10);
	}
	say("shub: 2: CHUB's domain powered on (STATUS %x)\n", rd(pmu, CHUB_STATUS));
	return true;
}

void
power_off(const char *why)
{
	if (!powered) {
		return;
	}
	(void)hakios_exynos_gpio_set(GPIO_PERIC0_PA + BANK_GPG0, PIN_NSTDBY, false);
	mcu_req(false);
	powered = false;
	state = "off";
	say("shub: the hub in standby again (NSTDBY low): %s\n", why);
}

/*
 * Order: LDO37, SPI, pin directions, then NSTDBY low for NSTDBY_LOW_MS and high; the chip starts in its ROM.
 */
bool
power_on(void)
{
	uint8_t ldo = 0;

	if (!chub_clocked()) {
		if (!chub_on_ok || (rd(pmu, CHUB_STATUS) & 0xf) == 0xf || !chub_power_on() || !chub_clocked()) {
			say("shub: 2: CHUB is off; stopping\n");
			return false;
		}
		if (!hakios_exynos_spi_map(&bus, say)) {
			return false;
		}
	}
	/* A warm restart leaves LDO37 on and the chip running whatever it last ran: a hub that has stopped answering (an
	 * assert in its ROM) stays that way through NSTDBY, which is only standby. Its supply off and on again starts it
	 * from cold, as a power-up does (shub_cold=0: not). */
	if (cold_start && hakios_acpm_pmic_read(HAKIOS_ACPM_PMIC_PMIC, LDO37_CTRL, &ldo) == 0 && (ldo & LDO_ON) == LDO_ON) {
		(void)hakios_exynos_gpio_out(GPIO_PERIC0_PA + BANK_GPG0, PIN_NSTDBY, false);
		(void)hakios_acpm_pmic_update(HAKIOS_ACPM_PMIC_PMIC, LDO37_CTRL, LDO_ON, 0);
		sleep_ms(LDO_OFF_MS);
		(void)hakios_acpm_pmic_update(HAKIOS_ACPM_PMIC_PMIC, LDO37_CTRL, LDO_ON, LDO_ON);
		say("shub: 2: LDO37 off for %u ms and on again: the chip starts from cold (shub_cold)\n", LDO_OFF_MS);
		sleep_ms(20);
	}
	if (hakios_acpm_pmic_read(HAKIOS_ACPM_PMIC_PMIC, LDO37_CTRL, &ldo) == 0 && (ldo & LDO_ON) != LDO_ON) {
		uint8_t back = 0;

		(void)hakios_acpm_pmic_update(HAKIOS_ACPM_PMIC_PMIC, LDO37_CTRL, LDO_ON, LDO_ON);
		(void)hakios_acpm_pmic_read(HAKIOS_ACPM_PMIC_PMIC, LDO37_CTRL, &back);
		say("shub: 2: LDO37 was off (%02x): on now (%02x); 20 ms\n", ldo, back);
		sleep_ms(20);
	}
	bus.div_ratio = div_ratio;
	hakios_exynos_spi_power(&bus);
	hakios_exynos_spi_reset(&bus);
	say("shub: 2: SPI set up: USI00 divider %08x (ratio %u)\n", rd(cmu_chub, CHUB_USI00_DIV),
	    (rd(cmu_chub, CHUB_USI00_DIV) & 0xf) + 1);
	(void)hakios_exynos_gpio_in(GPIO_CHUB_PA + BANK_GPH0, PIN_MCU_RESP);
	(void)hakios_exynos_gpio_out(GPIO_CHUB_PA + BANK_GPH0, PIN_MCU_REQ, false);
	(void)hakios_exynos_gpio_in(GPIO_ALIVE_PA + BANK_GPA1, PIN_HOST_REQ);
	(void)hakios_exynos_gpio_out(GPIO_ALIVE_PA + BANK_GPA0, PIN_AP_SLEEP, true);
	(void)hakios_exynos_gpio_out(GPIO_PERIC0_PA + BANK_GPG0, PIN_NSTDBY, false);
	powered = true;
	state = "powered";
	sleep_ms(NSTDBY_LOW_MS);
	(void)hakios_exynos_gpio_set(GPIO_PERIC0_PA + BANK_GPG0, PIN_NSTDBY, true);
	sleep_ms(AFTER_POWER_MS);
	look_pins("2");
	return true;
}
