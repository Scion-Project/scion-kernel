#define HAKIOS_SOC_FIXED
/*
 * hakios.exynos_camera_pmic.c: the supplies and the sensor clock: the S2MPB02 LDOs and BUCKs of the front camera and
 * the rear one's share (only the registers and values allowed, each read back), CIS_CLK1, the power-down in the
 * module's order, the look at the supplies. One file of the Galaxy S9's camera driver: hakios.exynos_camera.c says
 * what the driver does, hakios.exynos_camera_internal.h what each file owns.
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
#include <sys/fcntl.h>
#include <sys/sysctl.h>
#include <sys/vnode.h>
#include <kern/kalloc.h>
#include <vm/vm_kern.h>
#include <sys/hakios.exynos_soc.h>
#include <sys/hakios.xnu.h>
#include "hakios.dev_strict.h"
#include "hakios.exynos_camera_switch.h"
#include "hakios.exynos_gpio.h"
#include "hakios.exynos_camera_hw.h"
#include "hakios.exynos_camera_math.h"
#ifndef HAKIOS_DEVICE_IS_STAR2LTE

#include "hakios.exynos_camera_internal.h"

/* ---- the S2MPB02 ---- */

#define PMIC            0x59
#define PMIC_ID         0x00
#define B2CTRL1         0x0D            /* BUCK2, VDD_EXT_1P3_PB02: [7:6] the enable (3: on) */
#define B2CTRL2         0x0E            /* BUCK2's voltage: 400 mV + 6.25 mV n */

const struct ldo ldos[] = {
	{ "VDDD_1.05V_VT (LDO5)", 0x22, 0x24, true },
	{ "VDDIO_1.8V_VT (LDO6)", 0x23, 0x30, true },
	{ "VDDA_2.8V_VT (LDO13)", 0x2A, 0x58, true },
	{ "VDDAF_2.8V_VT (LDO16)", 0x2D, 0x58, true },
};

struct hakios_hsi2c pmic_bus = {
	.name = "cam-s2mpb02",
	.regs_pa = EXYNOS_PERIC1_USI10_HSI2C0_PA,                  /* hsi2c@10920000: USI10 of PERIC1 */
	.usi_mode_pa = EXYNOS_PERIC1_USI10_MODE_PA,              /* usi@1081103C: its mode word */
	.cmu_pa = EXYNOS_CMU_PERIC1_PA, .cmu_size = 0x4000,       /* CMU_PERIC1 */
	.gates = { 0x2048, 0x20AC, 0x2114, 0x2118 }, .ngates = 4,
	.qch = 0x3050, .div = 0x1828, .mux = 0x0120,       /* DIV_CLK_PERIC1_USI10_USI; MUX_CLKCMU_PERIC1_IP_USER */
	.pins_pa = EXYNOS_GPIO_PERIC1_PA + 0x40,                  /* gpp6: SCL pin 0, SDA pin 1, function 2 */
	.pins_mask = 0xffu, .pins_want = 0x22u,
	.ipclk_mhz = 400, .bus_hz = 100000,     /* the device tree gives this bus no speed: Linux's default */
};
uint8_t sensor_addr = SENSOR;    /* the one used: the scan's or cam_s9_addr's, if not 0x35 */
uint8_t sensor_addr_given = SENSOR;      /* cam_s9_addr's, or 0x35 */

struct hakios_hsi2c sensor_bus = {
	.name = "cam-3h1",
	.regs_pa = EXYNOS_PERIC1_USI08_HSI2C1_PA,                  /* hsi2c@108F0000: USI08_I2C of PERIC1 (hsi2c21) */
	.usi_mode_pa = EXYNOS_PERIC1_USI08_MODE_PA,              /* usi@1081102C: USI08's mode word ("i2c" in the device tree) */
	.cmu_pa = EXYNOS_CMU_PERIC1_PA, .cmu_size = 0x4000,       /* CMU_PERIC1 */
	/* GATE_CLK_PERIC1_USI_I2C, RSTNSYNC_CLK_PERIC1_USI08_I2C, USI08_I2C IPCLK, USI08_I2C PCLK */
	.gates = { 0x2050, 0x2098, 0x20EC, 0x20F0 }, .ngates = 4,
	.qch = 0x303C, .div = 0x1830, .mux = 0x0120,       /* QCH_CON_USI08_I2C_QCH; DIV_CLK_PERIC1_USI_I2C */
	.pins_pa = EXYNOS_GPIO_PERIC1_PA + 0x20,                  /* gpp5: SCL pin 2, SDA pin 3, function 3 */
	.pins_mask = 0xff00u, .pins_want = 0x3300u,
	.ipclk_mhz = 400, .bus_hz = 400000,     /* clock-frequency = <400000> */
};
struct hakios_hsi2c *sbus = &sensor_bus;        /* the bus of the camera of this run: the rear one's with cam_rear=1 */

vm_offset_t peric0, peric1, cmu_top;
uint8_t found[NLDOS];            /* each LDO's register as found */
static bool mine[NLDOS];                /* switched on by this run */
uint8_t b2ctrl1_found, b2ctrl2_found;    /* BUCK2's two registers as found */
static bool buck2_mine;                 /* BUCK2 switched on by this run */
bool broken;                     /* a write did not read back, or the bus failed: no more writing */
bool powered;                    /* the sensor's power-up was begun */
static uint32_t gate_found, mux_found, div_found, qch_found;
static bool clock_mine;
void hakios_ak737x_down(void);
uint32_t cam_af;
bool hakios_s9rear_look(void);
bool hakios_s9rear_up(void);
void hakios_s9rear_down(void);
void hakios_s9rear_lens_up(void);
void hakios_s9rear_lens_down(void);
bool hakios_s9cam_pb02_on(uint32_t which);
void hakios_s9cam_pb02_off(uint32_t which);
uint32_t cam_rear;               /* the camera of the run (with cam_switch=1: of the stream, side_set()) is the rear one */
uint32_t cam_switch;             /* cam_switch=1: both cameras in the run (THE SWITCH, above) */
struct camsw camsw;              /* cam_switch=1: which camera, asked and streaming (under s9cam_lock) */
#define B1CTRL1         0x0B            /* BUCK1, VDD_EXT_1P3_PB03 (the S2MPB03's low-voltage input): as BUCK2's two */
#define B1CTRL2         0x0C
static const struct ldo rear_ldos[] = {
	{ "VDDAF_COMMON_CAM (LDO14, 3.3 V)", 0x2B, 0x6C, true },
	{ "VDDD_1.8V_OIS (LDO10, 1.8 V)", 0x27, 0x30, true },
	{ "VDDD_2.8V_OIS (LDO15, 2.8 V)", 0x2C, 0x58, true },
};
#define NREAR           (sizeof(rear_ldos) / sizeof(rear_ldos[0]))
static uint8_t rear_found[NREAR], b1ctrl1_found, b1ctrl2_found;
static bool rear_mine[NREAR], buck1_mine, rear_looked;

static uint32_t
pmic_get(uint8_t reg, uint8_t *value)
{
	return hakios_hsi2c_read_reg(&pmic_bus, PMIC, reg, value, 1);
}

/* what may be written to the S2MPB02: the four LDOs at Android's voltage, on or off; BUCK2 at 1.3 V, on or off */
static bool
pmic_allowed(uint8_t reg, uint8_t value)
{
	for (uint32_t i = 0; i < NLDOS; i++) {
		if (ldos[i].switched && reg == ldos[i].reg) {
			return value == ldos[i].vsel || value == (LDO_ON | ldos[i].vsel);
		}
	}
	for (uint32_t i = 0; cam_rear && i < NREAR; i++) {
		if (reg == rear_ldos[i].reg) {
			return value == rear_ldos[i].vsel || value == (LDO_ON | rear_ldos[i].vsel);
		}
	}
	if (cam_rear && reg == B1CTRL2) {
		return value == BUCK2_VSEL;     /* 1.3 V, as BUCK2's */
	}
	if (cam_rear && reg == B1CTRL1) {
		return (value & ~BUCK_ON) == (b1ctrl1_found & ~BUCK_ON) && ((value & BUCK_ON) == 0 || (value & BUCK_ON) == BUCK_ON);
	}
	if (reg == B2CTRL2) {
		return value == BUCK2_VSEL;
	}
	if (reg == B2CTRL1) {
		return (value & ~BUCK_ON) == (b2ctrl1_found & ~BUCK_ON) && ((value & BUCK_ON) == 0 || (value & BUCK_ON) == BUCK_ON);
	}
	return false;
}

/* The only way anything reaches the S2MPB02: a register and a value pmic_allowed() takes; read back. */
static bool
pmic_put(uint8_t reg, uint8_t value, const char *name)
{
	uint8_t buf[2], back = 0;
	bool same;

	if (broken || !pmic_allowed(reg, value)) {
		if (!broken) {
			say("exynos_camera: S2MPB02 %#x (%s) = %#x refused: not a value this driver writes\n", reg, name, value);
		}
		return false;
	}
	buf[0] = reg;
	buf[1] = value;
	if (hakios_hsi2c_message(&pmic_bus, PMIC, false, buf, 2, true) != 0 || pmic_get(reg, &back) != 0) {
		same = false;
	} else {
		/* BUCK2's control register: its enable bits read back (the rest is as found and not ours) */
		same = (reg == B2CTRL1 || reg == B1CTRL1) ? (back & BUCK_ON) == (value & BUCK_ON) : back == value;
	}
	if (!same) {
		say("exynos_camera: S2MPB02 %#x (%s): wrote %#x, read back %#x (bus %#x): no more writing for this run\n",
		    reg, name, value, back, pmic_bus.last_error);
		broken = true;
		return false;
	}
	return true;
}

static bool
ldo_put(uint32_t i, bool on)
{
	if (i >= NLDOS || !ldos[i].switched) {
		return false;
	}
	return pmic_put(ldos[i].reg, (uint8_t)((on ? LDO_ON : 0) | ldos[i].vsel), ldos[i].name);
}

/* BUCK2 (VDD_EXT_1P3_PB02) at 1.3 V and on, unless it was found on (then it is left as it is) */
bool
buck2_on(void)
{
	if ((b2ctrl1_found & BUCK_ON) == BUCK_ON) {
		say("exynos_camera: 2: VDD_EXT_1P3_PB02 (BUCK2) was on already (%#x, voltage %#x): left as it is\n",
		    b2ctrl1_found, b2ctrl2_found);
		return true;
	}
	if (b2ctrl2_found != BUCK2_VSEL && !pmic_put(B2CTRL2, BUCK2_VSEL, "BUCK2's voltage")) {
		return false;
	}
	buck2_mine = true;
	if (!pmic_put(B2CTRL1, (uint8_t)((b2ctrl1_found & ~BUCK_ON) | BUCK_ON), "VDD_EXT_1P3_PB02 (BUCK2)")) {
		return false;
	}
	say("exynos_camera: 2: VDD_EXT_1P3_PB02 (BUCK2) on at 1.3 V (B2CTRL1 %#x, B2CTRL2 %#x)\n",
	    (b2ctrl1_found & ~BUCK_ON) | BUCK_ON, BUCK2_VSEL);
	return true;
}

static void
buck2_off(void)
{
	if (buck2_mine) {
		bool was_broken = broken;

		broken = false;         /* switching off is always tried */
		if (pmic_put(B2CTRL1, (uint8_t)(b2ctrl1_found & ~BUCK_ON), "VDD_EXT_1P3_PB02 (BUCK2)")) {
			buck2_mine = false;
		}
		broken = broken || was_broken;
	}
}

/* an LDO to Android's voltage and on, unless it was found on (then it is left as it is) */
bool
ldo_on(uint32_t i)
{
	if (found[i] & LDO_ON) {
		say("exynos_camera: 2: %s was on already (%#x): left as it is\n", ldos[i].name, found[i]);
		return true;
	}
	if ((found[i] & LDO_VSEL) != ldos[i].vsel && !ldo_put(i, false)) {
		return false;
	}
	mine[i] = true;
	if (!ldo_put(i, true)) {
		return false;
	}
	say("exynos_camera: 2: %s on (%#x)\n", ldos[i].name, LDO_ON | ldos[i].vsel);
	spin_us(200);
	return true;
}

static void
ldo_off(uint32_t i)
{
	if (mine[i]) {
		bool was_broken = broken;

		broken = false;         /* switching off is always tried */
		if (ldo_put(i, false)) {
			mine[i] = false;
		}
		broken = broken || was_broken;
	}
}

/* ---- the rear camera's part of the S2MPB02 (cam_rear=1): BUCK1 and three LDOs ---- */

/* one of the rear camera's three LDOs to the device tree's voltage and on, unless it was found on; said */
bool
hakios_s9cam_pb02_on(uint32_t i)
{
	if (!cam_rear || !rear_looked || i >= NREAR) {
		return false;
	}
	if (rear_found[i] & LDO_ON) {
		say("exynos_camera: rear: %s was on already (%#x): left as it is\n", rear_ldos[i].name, rear_found[i]);
		return true;
	}
	if ((rear_found[i] & LDO_VSEL) != rear_ldos[i].vsel && !pmic_put(rear_ldos[i].reg, rear_ldos[i].vsel, rear_ldos[i].name)) {
		return false;
	}
	rear_mine[i] = true;
	if (!pmic_put(rear_ldos[i].reg, (uint8_t)(LDO_ON | rear_ldos[i].vsel), rear_ldos[i].name)) {
		return false;
	}
	say("exynos_camera: rear: S2MPB02 write: %#x = %#x (%s on), read back the same\n", rear_ldos[i].reg,
	    LDO_ON | rear_ldos[i].vsel, rear_ldos[i].name);
	spin_us(200);
	return true;
}

void
hakios_s9cam_pb02_off(uint32_t i)
{
	if (cam_rear && i < NREAR && rear_mine[i]) {
		bool was_broken = broken;

		broken = false;         /* switching off is always tried */
		if (pmic_put(rear_ldos[i].reg, rear_ldos[i].vsel, rear_ldos[i].name)) {
			rear_mine[i] = false;
			say("exynos_camera: rear: S2MPB02 write: %#x = %#x (%s off), read back the same\n", rear_ldos[i].reg,
			    rear_ldos[i].vsel, rear_ldos[i].name);
		}
		broken = broken || was_broken;
	}
}

/* BUCK1 (VDD_EXT_1P3_PB03) at 1.3 V and on, unless it was found on (the device tree has it always on) */
static bool
buck1_on(void)
{
	if ((b1ctrl1_found & BUCK_ON) == BUCK_ON) {
		return true;
	}
	if (b1ctrl2_found != BUCK2_VSEL && !pmic_put(B1CTRL2, BUCK2_VSEL, "BUCK1's voltage")) {
		return false;
	}
	buck1_mine = true;
	if (!pmic_put(B1CTRL1, (uint8_t)((b1ctrl1_found & ~BUCK_ON) | BUCK_ON), "VDD_EXT_1P3_PB03 (BUCK1)")) {
		return false;
	}
	say("exynos_camera: rear: S2MPB02 write: VDD_EXT_1P3_PB03 (BUCK1) on at 1.3 V (B1CTRL1 %#x, B1CTRL2 %#x)\n",
	    (b1ctrl1_found & ~BUCK_ON) | BUCK_ON, BUCK2_VSEL);
	spin_us(200);
	return true;
}

static void
buck1_off(void)
{
	if (buck1_mine) {
		bool was_broken = broken;

		broken = false;
		if (pmic_put(B1CTRL1, (uint8_t)(b1ctrl1_found & ~BUCK_ON), "VDD_EXT_1P3_PB03 (BUCK1)")) {
			buck1_mine = false;
			say("exynos_camera: rear: S2MPB02 write: VDD_EXT_1P3_PB03 (BUCK1) off again (B1CTRL1 %#x)\n",
			    b1ctrl1_found & ~BUCK_ON);
		}
		broken = broken || was_broken;
	}
}

/* step 1's reads for the rear camera: BUCK1 and the three LDOs on the S2MPB02 as found, then the S2MPB03 (the rear file) */
static bool
rear_look_supplies(void)
{
	if (pmic_get(B1CTRL1, &b1ctrl1_found) != 0 || pmic_get(B1CTRL2, &b1ctrl2_found) != 0) {
		say("exynos_camera: rear: 1: BUCK1's registers cannot be read (%x)\n", pmic_bus.last_error);
		return false;
	}
	say("exynos_camera: rear: 1: VDD_EXT_1P3_PB03 (BUCK1, the S2MPB03's input): B1CTRL1 %#x (%s), B1CTRL2 %#x (voltage code; "
	    "the device tree's %#x, 1.3 V)\n", b1ctrl1_found, (b1ctrl1_found & BUCK_ON) == BUCK_ON ? "on" :
	    (b1ctrl1_found & BUCK_ON) ? "in another mode" : "off", b1ctrl2_found, BUCK2_VSEL);
	for (uint32_t i = 0; i < NREAR; i++) {
		if (pmic_get(rear_ldos[i].reg, &rear_found[i]) != 0) {
			say("exynos_camera: rear: 1: %s cannot be read (%x)\n", rear_ldos[i].name, pmic_bus.last_error);
			return false;
		}
		say("exynos_camera: rear: 1: %s: %#x (%s, voltage code %#x, the device tree's %#x)\n", rear_ldos[i].name,
		    rear_found[i], (rear_found[i] & LDO_ON) ? "on" : "off", rear_found[i] & LDO_VSEL, rear_ldos[i].vsel);
	}
	rear_looked = true;
	return hakios_s9rear_look();
}

/* step 2 for the rear camera: BUCK1 seen on (or switched on), then the rear file's power-up and ID */
bool
rear_sensor_up(void)
{
	for (uint32_t i = 0; i < NREAR; i++) {
		if ((rear_found[i] & LDO_ON) && (rear_found[i] & LDO_VSEL) != rear_ldos[i].vsel) {
			say("exynos_camera: rear: 2: %s is on at another voltage: someone else has it; nothing is written\n",
			    rear_ldos[i].name);
			return false;
		}
	}
	if ((b1ctrl1_found & BUCK_ON) != 0 && ((b1ctrl1_found & BUCK_ON) != BUCK_ON || b1ctrl2_found != BUCK2_VSEL)) {
		say("exynos_camera: rear: 2: BUCK1 is on in another mode or at another voltage (%#x, %#x): nothing is written\n",
		    b1ctrl1_found, b1ctrl2_found);
		return false;
	}
	powered = true;
	if (!buck1_on() || !hakios_s9rear_up()) {
		hakios_s9rear_down();
		buck1_off();
		powered = false;
		return false;
	}
	hakios_s9rear_lens_up();        /* the lens's bus; the OIS and the aperture as their boot-args say */
	if (cam_af) {
		hakios_ak737x_up();
	}
	return true;
}

static void
rear_power_down(void)
{
	if (cam_af) {
		hakios_ak737x_down();   /* the lens parked and its chip asleep while VDDAF_COMMON is still there */
	}
	hakios_s9rear_lens_down();
	hakios_s9rear_down();
	buck1_off();
	powered = false;
}

/*
 * The pins are changed through hakios.exynos_gpio.h (a bank by its physical address): a bank has no set or clear
 * register, the reset's (GPG2) is the torch's and Bluetooth's too, and a private read and write here could undo theirs.
 * The mappings below (peric0, peric1) are for reading the pins back only.
 */
void
clock_on(void)
{
	gate_found = rd(cmu_top, CIS1_GATE);
	mux_found = rd(cmu_top, CIS1_MUX);
	div_found = rd(cmu_top, CIS1_DIV);
	qch_found = rd(cmu_top, CIS1_QCH);
	if ((mux_found & 1) != 0 || (div_found & 0x1f) != 0) {
		/* the mux on OSCCLK and undivided: 26 MHz, what Android sets; written only when it is not so already */
		wr(cmu_top, CIS1_MUX, mux_found & ~1u);
		wr(cmu_top, CIS1_DIV, div_found & ~0x1fu);
	}
	wr(cmu_top, CIS1_QCH, qch_found | 3);
	wr(cmu_top, CIS1_GATE, gate_found | GATE_MANUAL | GATE_ON);
	clock_mine = true;
	say("exynos_camera: 2: CIS_CLK1: mux %x -> %x, divider %x -> %x, gate %x -> %x (26 MHz from OSCCLK)\n", mux_found,
	    rd(cmu_top, CIS1_MUX), div_found, rd(cmu_top, CIS1_DIV), gate_found, rd(cmu_top, CIS1_GATE));
}

/* The power-down, in the module file's order; only what this run switched on. */
void
power_down(void)
{
	if (!powered) {
		return;
	}
	if (cam_rear) {
		rear_power_down();
		return;
	}
	if (cam_af) {
		hakios_ak737x_down();   /* the lens parked and its chip asleep while VDDAF is still there */
	}
	(void)hakios_exynos_gpio_out(GPIO_PERIC1_PA + GPC1, MCLK_PIN, false);
	(void)hakios_exynos_gpio_out(GPIO_PERIC0_PA + GPG2, RESET_PIN, false);
	spin_us(1000);
	(void)hakios_exynos_gpio_function(GPIO_PERIC1_PA + GPP5, 2, 0);
	(void)hakios_exynos_gpio_function(GPIO_PERIC1_PA + GPP5, 3, 0);
	ldo_off(VDDAF);
	ldo_off(VDDD);
	ldo_off(VDDA);
	ldo_off(VDDIO);
	buck2_off();
	if (clock_mine) {
		wr(cmu_top, CIS1_GATE, gate_found);
		wr(cmu_top, CIS1_QCH, qch_found);
		wr(cmu_top, CIS1_DIV, div_found);
		wr(cmu_top, CIS1_MUX, mux_found);
		clock_mine = false;
	}
	powered = false;
	say("exynos_camera: powered down: MCLK and reset low, the bus pins inputs, BUCK2 and the LDOs %s; CIS_CLK1's gate "
	    "%x again\n", (mine[VDDD] || mine[VDDA] || mine[VDDIO] || mine[VDDAF] || buck2_mine) ?
	    "NOT ALL OFF (a write failed)" : "off as found", gate_found);
}

/* step 1's reads: the S2MPB02's ID and the four LDOs as found (what ldo_on() and ldo_off() go by) */
bool
look_supplies(void)
{
	uint8_t id = 0;

	hakios_hsi2c_power(&pmic_bus);
	hakios_hsi2c_reset(&pmic_bus);
	if (pmic_get(PMIC_ID, &id) != 0) {
		say("exynos_camera: 1: the S2MPB02 does not answer at 0x%x (%x)\n", PMIC, pmic_bus.last_error);
		return false;
	}
	say("exynos_camera: 1: S2MPB02 ID %#x\n", id);
	if (pmic_get(B2CTRL1, &b2ctrl1_found) != 0 || pmic_get(B2CTRL2, &b2ctrl2_found) != 0) {
		say("exynos_camera: 1: BUCK2's registers cannot be read (%x)\n", pmic_bus.last_error);
		return false;
	}
	say("exynos_camera: 1: VDD_EXT_1P3_PB02 (BUCK2): B2CTRL1 %#x (%s), B2CTRL2 %#x (voltage code; Android's %#x, 1.3 V)\n",
	    b2ctrl1_found, (b2ctrl1_found & BUCK_ON) == BUCK_ON ? "on" : (b2ctrl1_found & BUCK_ON) ? "in another mode" : "off",
	    b2ctrl2_found, BUCK2_VSEL);
	for (uint32_t i = 0; i < NLDOS; i++) {
		if (pmic_get(ldos[i].reg, &found[i]) != 0) {
			say("exynos_camera: 1: %s cannot be read (%x)\n", ldos[i].name, pmic_bus.last_error);
			return false;
		}
		say("exynos_camera: 1: %s: %#x (%s, voltage code %#x, Android's %#x)\n", ldos[i].name, found[i],
		    (found[i] & LDO_ON) ? "on" : "off", found[i] & LDO_VSEL, ldos[i].vsel);
	}
	if (cam_rear) {
		return rear_look_supplies();    /* (with cam_switch=1 the front camera's were read above: both are looked at) */
	}
	if (cam_switch && camsw.rear_offered && !rear_look_supplies()) {
		say("exynos_camera: switch: the rear camera's supplies could not be read: the front camera only in this run\n");
		camsw.rear_offered = false;
	}
	return true;
}

#endif /* HAKIOS_DEVICE_IS_STAR2LTE */
