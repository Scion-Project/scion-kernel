#define HAKIOS_SOC_FIXED
/*
 * hakios.exynos_camera_star2_pmic.c: the front camera's supplies on the S2MPB02 (under the flashlight's bus lock:
 * pmic_lock) and CIS_CLK1, the power-down, the look at the supplies. One file of the Galaxy S9+'s camera driver
 * (original port by Anan Jaser): hakios.exynos_camera_star2.c says what the driver does,
 * hakios.exynos_camera_star2_internal.h what each file owns.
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

/* the S2MPB02's I2C controller is the flashlight's too (hakios.s2mpb02_torch.c): one transfer at a time */
void hakios_s2mpb02_bus_lock(void);
void hakios_s2mpb02_bus_unlock(void);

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
	/* Star2's rear camera: VDDAF_COMMON_CAM, 3.3 V = 108 (0x6C), its module's common lens-motor supply */
	{ "VDDAF_COMMON_CAM 3.3V (LDO14)", 0x2B, 0x6C, true },
	/*
	 * ... and the logic supplies of its module's OIS controller (ois@24), which sits on the lens motor's bus: unpowered
	 * it held that bus (12 Nov: the AK737x's every transfer timed out). VDDD_1.8V_OIS (LDO10, 1.8 V = 48) and
	 * VDDD_2.8V_OIS (LDO15, 2.8 V = 88); the OIS motor's VDD_VM_2.8V_OIS and its reset are left alone
	 */
	{ "VDDD_1.8V_OIS (LDO10)", 0x27, 0x30, true },
	{ "VDDD_2.8V_OIS (LDO15)", 0x2C, 0x58, true },
	/*
	 * Star2's telephoto camera (S5K3M3), Apollo's fimc-is-device-module-3m3.c with the star2 device tree's regulators:
	 * VDDD_1.05V_SUB (LDO3, 1.05 V = 36 of 12.5 mV), VDDIO_1.8V_SUB (LDO7, 48 of 25 mV), VDDA_2.8V_SUB (LDO11, 88),
	 * VDDAF_2.8V_SUB (LDO12, 88). LDOn's control register is 0x1D + n (s2mpb02-private.h: L1CTRL to L18CTRL in a row)
	 */
	{ "VDDD_1.05V_SUB (LDO3)", 0x20, 0x24, true },
	{ "VDDIO_1.8V_SUB (LDO7)", 0x24, 0x30, true },
	{ "VDDA_2.8V_SUB (LDO11)", 0x28, 0x58, true },
	{ "VDDAF_2.8V_SUB (LDO12)", 0x29, 0x58, true },
};
#define NLDOS           (sizeof(ldos) / sizeof(ldos[0]))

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

/* ---- the sensor's bus ---- */

#define SENSOR          0x35            /* the device tree's (fimc-is-3h1@35, reg = <53>): 7 bits */
uint8_t sensor_addr = SENSOR;    /* the one used: the scan's or cam_s9_addr's, if not 0x35 */
uint8_t sensor_addr_given = SENSOR;      /* cam_s9_addr's, or 0x35 */
uint32_t rear_probe;                    /* cam_s9_rear_probe: 1 topology, 2 power and read S5K2L3 ID */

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

/* Star2 primary rear camera: dedicated camera I2C0 and its S2MPB03 rail PMIC. */
struct hakios_hsi2c rear_bus = {
	.name = "cam-2l3", .regs_pa = 0x10860000,
	.cmu_pa = EXYNOS_CMU_PERIC1_PA, .cmu_size = 0x4000,
	.gates = { 0x2020, 0x2004, 0x2060, 0x2064 }, .ngates = 4,
	.qch = 0x3008, .div = 0x1800, .mux = 0x0120,
	.pins_pa = EXYNOS_GPIO_PERIC1_PA + 0x60, .pins_mask = 0xff, .pins_want = 0x22,
	.ipclk_mhz = 400, .bus_hz = 400000,
};
uint8_t rear_addr = 0x10;        /* fimc-is-2l3@10 */

/*
 * Star2's telephoto camera: its own camera I2C2 (hsi2c@10880000, I2C_CAM2 of PERIC1, no USI selector), gpc0-4 SCL and
 * gpc0-5 SDA (function 2, "hsi2c2-bus", pull-ups pud 3: set by tele_up()). cmucal-sfr.c: GATE_CLK_PERIC1_I2C_CAM2
 * 0x2028, its RSTNSYNC 0x200C, IPCLK 0x2070, PCLK 0x2074; QCH_CON_I2C_CAM2 0x3010; DIV_CLK_PERIC1_I2C_CAM2 0x1808
 */
struct hakios_hsi2c tele_bus = {
	.name = "cam-3m3", .regs_pa = 0x10880000,
	.cmu_pa = EXYNOS_CMU_PERIC1_PA, .cmu_size = 0x4000,
	.gates = { 0x2028, 0x200c, 0x2070, 0x2074 }, .ngates = 4,
	.qch = 0x3010, .div = 0x1808, .mux = 0x0120,
	.pins_pa = EXYNOS_GPIO_PERIC1_PA + 0x60, .pins_mask = 0x00ff0000u, .pins_want = 0x00220000u,
	.ipclk_mhz = 400, .bus_hz = 400000,
};
uint8_t tele_addr = 0x2D;        /* fimc-is-3m3@2D */
struct cam_path paths[NPATHS];
struct cam_path *cur = &paths[FRONT];
uint32_t cam_rear;               /* cam_s9_rear: the rear camera's stream */
bool rear_broken;                /* it failed this run: the front camera's frames only from now on */
uint32_t cam_tele;               /* cam_s9_tele: the telephoto's stream */
uint32_t tele_probe;             /* cam_s9_tele_probe: power it up at the start and read its ID */
bool tele_broken;                /* it failed (or did not answer) this run: never again until the next boot */
/*
 * kern.hakios.camera_tele, for user space (camera_device.c: whether to offer a telephoto stream): 0 none (not Star2,
 * cam_s9_tele=0, or it failed: its probe or a stream), 1 its stream is offered (not probed at the start), 2 it answered
 * at the start's probe and its stream is offered
 */
uint32_t tele_state;
SYSCTL_DECL(_kern_hakios);
SYSCTL_UINT(_kern_hakios, OID_AUTO, camera_tele, CTLFLAG_RD | CTLFLAG_LOCKED | CTLFLAG_KERN, &tele_state, 0,
    "Star2's telephoto camera: 0 none or failed, 1 offered, 2 offered and answered at the start");

vm_offset_t peric0, peric1, cmu_top;
uint8_t found[NLDOS];            /* each LDO's register as found */
bool mine[NLDOS];                /* switched on by this run */
uint8_t b2ctrl1_found, b2ctrl2_found;    /* BUCK2's two registers as found */
bool buck2_mine;                 /* BUCK2 switched on by this run */
bool broken;                     /* a write did not read back, or the bus failed: no more writing */
bool powered;                    /* the sensor's power-up was begun */
static uint32_t gate_found, mux_found, div_found, qch_found;
static bool clock_mine;

/* the flashlight's driver shares the controller; on the run's way out (one processor, no locks) it is not asked */
static void
pmic_lock(void)
{
	if (!leaving) {
		hakios_s2mpb02_bus_lock();
	}
}

static void
pmic_unlock(void)
{
	if (!leaving) {
		hakios_s2mpb02_bus_unlock();
	}
}

static uint32_t
pmic_get_locked(uint8_t reg, uint8_t *value)
{
	return hakios_hsi2c_read_reg(&pmic_bus, PMIC, reg, value, 1);
}

static uint32_t
pmic_get(uint8_t reg, uint8_t *value)
{
	uint32_t error;

	pmic_lock();
	error = pmic_get_locked(reg, value);
	pmic_unlock();
	return error;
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
	pmic_lock();
	if (hakios_hsi2c_message(&pmic_bus, PMIC, false, buf, 2, true) != 0 || pmic_get_locked(reg, &back) != 0) {
		pmic_unlock();
		same = false;
	} else {
		pmic_unlock();
		/* BUCK2's control register: its enable bits read back (the rest is as found and not ours) */
		same = reg == B2CTRL1 ? (back & BUCK_ON) == (value & BUCK_ON) : back == value;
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

void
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

void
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

/*
 * The pins are changed through hakios.exynos_gpio.h (a bank by its physical address, under the bank's lock): the banks
 * are shared with other drivers and have no set or clear register. The mappings (peric0, peric1, cmgp_gpio) are for
 * reading the pins back only.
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
	if (cur == &paths[REAR]) {
		rear_down();
		return;
	}
	if (cur == &paths[TELE]) {
		tele_down();
		return;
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
	return true;
}

#endif /* HAKIOS_DEVICE_IS_STAR2LTE */
