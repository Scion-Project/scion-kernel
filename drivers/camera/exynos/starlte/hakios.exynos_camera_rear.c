// SPDX-License-Identifier: MIT-0
/*
 * The Galaxy S9's rear camera (starlte, Exynos 9810): a Samsung S5K2L3 (Android's camera 0, "fimc-is_sensor_2l3"), its
 * supplies, clock, reset and bus, and its register tables. hakios.exynos_camera.c, the front camera's driver, does the
 * rest (the ISPPRE domain, the CSIS, its DMA, the frames, /dev/hakios-camera) and calls in here for the rear camera's own
 * parts. Only with boot-arg cam_rear=1 in a run with cam_s9=N on this phone (or cam_switch=1 with cam_s9=7, where the run
 * has both cameras): with neither, nothing below runs, no register named here is read or written, and the front camera is
 * as it was. Every address and number is this
 * phone's, from its device tree and the S9 kernel's camera driver (fimc-is2), read as data.
 *
 * THE HARDWARE
 *   the sensor     0x10 (7 bits; 0x20 as Samsung's node name writes it) on hsi2c@10860000, "I2C_CAM0" of PERIC1 (an
 *                  HSI2C of its own: no USI mode word), 400 kHz; its pins gpc0-0 (SCL) and gpc0-1 (SDA) of PERIC1's GPIO
 *                  (0x10830060), function 2 with the pins' pull-ups (PUD 3) while it is on ("hsi2c0-bus"), inputs
 *                  without a pull when off ("hsi2c0-bus-in"). In CMU_PERIC1: GATE_CLK_PERIC1_I2C_CAM0 0x2020, its reset
 *                  synchroniser's clock 0x2004, IPCLK 0x2060, PCLK 0x2064, QCH_CON_I2C_CAM0_QCH 0x3008,
 *                  DIV_CLK_PERIC1_I2C_CAM0 0x1800. 16-bit register addresses, MIPI CCS's map as the front sensor's:
 *                  the model ID at 0x0000 (16 bits), the revision at 0x0002, the frame count at 0x0005
 *   reset          gpg2-6 of PERIC0's GPIO (0x104300C0), an output, high = running. On this board it is the OIS
 *                  controller's reset as well (the module file: "star1: use cam_reset and ois_reset in common")
 *   MCLK           CIS_CLK0 of CMU_TOP: MUX_CLKCMU_CIS_CLK0 0x1018 [0] (0: OSCCLK, 26 MHz), the divider 0x1814 [4:0],
 *                  the gate 0x2018 (bit 20 manual, 21 on), its Q-channel 0x3004; 26 MHz (EXT_CLK_Mhz). Out on gpc1-4
 *                  of PERIC1's GPIO (0x10830080), function 2, no pull ("fimc_is_mclk0_fn"); an output, low, pulled
 *                  down, when off ("fimc_is_mclk0_out")
 *   the supplies   seven on the S2MPB03 (0x56 on hsi2c@14300000, USI00 of the CMGP block: mode word usi@14212000,
 *                  "i2c"; pins gpm0-0 (SCL) and gpm1-0 (SDA) of CMGP's GPIO, 0x14220000 and 0x14220020, function 2, no
 *                  pull; in CMU_CMGP: GATE_CLK_USI_CMGP00 0x2008, IPCLK 0x2090, PCLK 0x2094, the reset synchroniser's
 *                  clock 0x2068, QCH_CON_USI_CMGP00_QCH 0x3044, the divider 0x1808, the mux 0x100C). Its registers:
 *                  0x00 the ID, 0x01 status, 0x02 control, 0x03-0x09 LDO1-7 (bit 7 on, [5:0] the voltage), 0x0A
 *                  LDO_SLEW1, 0x0B LDO_SLEW2. The voltage: LDO1, 2 and 4 700 mV + 12.5 mV n, LDO3 700 mV + 25 mV n,
 *                  LDO5, 6 and 7 1.8 V + 25 mV n:
 *                    VDDD_1.0V_CAM      LDO1, 0x03, 1.025 V = 26 (the module file asks 1.025 V of 0.975-1.025)
 *                    VDDQ_1.1V_CAM      LDO2, 0x04, 1.1 V   = 32
 *                    VDDIO_1.8V_CAM     LDO3, 0x05, 1.8 V   = 44
 *                    VDDD_RET_1.0V_CAM  LDO4, 0x06, 1.025 V = 26 (the module file asks 1.025 V when the camera is on)
 *                    VDDA_2.15V_CAM     LDO5, 0x07, 2.15 V  = 14
 *                    VDDA_2.95V_CAM     LDO6, 0x08, 2.95 V  = 46
 *                    VDD_VM_2.8V_OIS    LDO7, 0x09, 2.8 V   = 40 (the OIS controller's)
 *                  and what Linux's driver sets once from the device tree's s2mpb03_pmic@56: LDO_SLEW1 bit 0 cleared
 *                  ("disable_ldo2_remote_sense"), LDO_SLEW2 bit 1 set ("slew2,dram_dsch2" = 1) and [7:6], [5:4]
 *                  cleared ("slew2,l5_slew", "slew2,l6_slew" = 0); written here only where a bit is found otherwise.
 *                  Its low-voltage LDOs are made from VDD_EXT_1P3_PB03, the S2MPB02's BUCK1 (always on in the device
 *                  tree): hakios.exynos_camera.c looks at it with its own BUCK2 and switches it on if it is off.
 *                  Three more on the S2MPB02 (0x59 on hsi2c@10920000, the front camera's chip: its writes stay in
 *                  hakios.exynos_camera.c's one function, which takes these three registers only with cam_rear=1):
 *                    VDDAF_COMMON_CAM   LDO14, 0x2B, 3.3 V = 108 (0x6C): the lens's motor (and the aperture's)
 *                    VDDD_1.8V_OIS      LDO10, 0x27, 1.8 V = 48 (the OIS controller's)
 *                    VDDD_2.8V_OIS      LDO15, 0x2C, 2.8 V = 88 (the OIS controller's)
 *   power-up       (the module file's NORMAL ON with CONFIG_OIS_USE, fimc-is-device-module-2l3.c, star's): reset low; VDDD_RET_1.0V_CAM at
 *                  1.025 V; VDDA_2.95V_CAM; VDDA_2.15V_CAM; VDDD_1.0V_CAM at 1.025 V; VDDAF_COMMON_CAM;
 *                  VDDIO_1.8V_CAM; VDDQ_1.1V_CAM, 1 ms; (the OIS's three: VDDD_1.8V_OIS, 100 us, VDD_VM_2.8V_OIS,
 *                  VDDD_2.8V_OIS, 1 ms); the bus pins to I2C; MCLK out on its pin, 1.5 ms; reset high, 10 ms. Each
 *                  supply is given 200 us (the S2MPB03's enable time is 150 us). CIS_CLK0 is switched on in CMU_TOP
 *                  before the first supply, as the front camera's is
 *   power-down     (NORMAL OFF): VDDAF_COMMON_CAM; VDDQ_1.1V_CAM; VDDD_1.0V_CAM; VDDA_2.95V_CAM; VDDA_2.15V_CAM; MCLK's
 *                  pin an output, low; reset low; the bus pins inputs; (VDDD_2.8V_OIS, VDD_VM_2.8V_OIS,
 *                  VDDD_1.8V_OIS); VDDD_RET_1.0V_CAM; VDDIO_1.8V_CAM; CIS_CLK0 as found. Android keeps
 *                  VDDD_RET_1.0V_CAM at 0.7 V between uses (the sensor's retention): not here, everything goes off
 *
 * THE OIS, THE APERTURE, THE LENS. The module also holds an optical stabiliser's controller (0x24 on hsi2c@10870000),
 * an aperture's driver (0x4C there) and the lens's motor (0x0C there: hakios.ak737x.c). The OIS controller's three
 * supplies are switched with the sensor's, in Android's order, in every run with cam_rear=1: its reset is the sensor's
 * (one pin for both on this board), and a controller held out of reset without its supplies would be fed through that
 * pin. Powered, it sits idle on the firmware in its own flash; nothing is written to it unless cam_rear_ois=2 asks for
 * its servo, and nothing ever to its flash. The aperture stays where it rests unless cam_rear_ap asks. Both are
 * further down, with the bus they share.
 *
 * Limits. Every write to the S2MPB03 goes through one function that takes only the seven LDO registers at the values
 * above (on or off) and the two slew registers' bits named above, and reads each back; a write that does not read back
 * stops the run's writing and everything is powered down in the power-down's order. A supply found on is left as it is
 * and left on at the end; one found on at another voltage stops the run before anything is written. Nothing else of the
 * chip is written. Every write is in the log.
 *
 * SEEN ON THE PHONE (12 November 2026, the iOS 27 kernel; the phone on a desk, its back up, a room with a window)
 *   the supplies   the S2MPB03 answers (ID 2); its seven voltage codes and both slew registers were the device tree's
 *                  already (the recovery's Linux leaves them so), BUCK1 on: only the enables were written
 *   the sensor     model ID 0x20C3, revision 0xA5 (setfile B's). It streams 2016 x 1512 at 30 frames a second WITHOUT
 *                  the firmware patch; CSIS0 took 1862 frames in a row with no link error
 *   the frames     at CLKCMU_ISPPRE_BUS 233 MHz every frame overflowed; at 466 MHz none. The test pattern generator
 *                  does not reach memory on that kernel for either camera, so none was seen through CSIS0
 *   the stream     30.1 frames a second, 0 lost, 0 FIFO errors; read() through the uncached mapping gave 5.8 frames a
 *                  second (102 ms to copy a frame out), with cam_s9_cached=1 450 of 450 frames at 29.6 a second
 *   the lens       an AK7374 (0x0E) at 0x0C. The table over the travel: sharpness 1173 at 0, 3100 at 160, 228 at 480;
 *                  the search ended at 160 three times running (another scene later: 120 and 144)
 *   the OIS        answers at 0x24: status 0x13, firmware "P84KL01", 26 MHz, error 0. The servo on in still mode: status
 *                  2; off again and the gyro asleep before the supplies went. With the phone still, of 0x0000-0x025F only
 *                  the 16 bits at 0x0070 changed between two looks; 0x0248 and 0x024A did not (stored offsets, it seems,
 *                  not the gyro's output). Nobody has moved the phone with the servo on yet
 *   the aperture   an AK7372 (0x0C) at 0x4C. Without 0xAE the iris did not move. With it, at one exposure: the middle of
 *                  the frame 96 of 959 at rest, 45 after F2.4, 101 after the close put it back at F1.5
 * Not done: the module's calibration (an SPI flash, "FROM", on SPI_CAM0: fimc-is-from-rear-2l3_v008.h) is not read; the
 * other modes of the sensor (4032 x 3024 with the phase-detection channel, the 120 and 240 frames a second ones) have
 * no table here; nothing in iOS's user space has read the device.
 *
 * Boot-args:
 *   cam_rear=1         the camera of this run (cam_s9=N's steps, camshot, the stream) is the rear one. With cam_switch=1
 *                      (hakios.exynos_camera.c) the first camera of the run, and this file is in use with or without it
 *   cam_rear_ois=N     the stabiliser: 1 its status, version and clock read, 2 that and its servo on (0 or none: powered
 *                      and left alone)
 *   cam_rear_ois_mode=M  with 2: 0 still (the default), 1 video, 5 centring
 *   cam_rear_ap=N      the iris: 1 a look, 15 or 24 put at F1.5 or F2.4 at each power-up (0 or none: left where it rests)
 *   cam_rear_addr=A    the sensor's 7-bit I2C address, if not 0x10 (the device tree's)
 *
 * Sources: the phone's device tree (exynos9810-starlte_eur_open_26.dts: hsi2c@10860000 and fimc-is-2l3@10,
 * fimc-is_sensor_2l3@20, hsi2c0-bus and hsi2c0-bus-in, the fimc_is_mclk0 pin states, hsi2c@14300000 and
 * s2mpb03_pmic@56 with its regulators, hsi2c34-bus, usi@14212000, s2mpb02_pmic@59's ldo10, ldo14, ldo15 and buck1) and,
 * of the S9 kernel, fimc-is-device-module-2l3.c (the order and the times), fimc-is-cis-2l3.c/.h,
 * drivers/regulator/s2mpb03.c and include/linux/regulator/s2mpb03.h, include/linux/mfd/s2mpb02-private.h,
 * cal-if/exynos9810/cmucal-sfr.c (CMU_PERIC1's, CMU_CMGP's and CMU_TOP's registers), pinctrl-exynos.c
 * (android_kernel_samsung_exynos9810, lineage-24.0; GPL: read for these facts, not copied).
 */
#include <kern/clock.h>
#include <libkern/libkern.h>
#include <mach/mach_time.h>
#include <mach/mach_types.h>
#include <pexpert/pexpert.h>
#include <sys/hakios.exynos_hsi2c.h>
#include <sys/hakios.exynos_soc.h>
#include <sys/sysctl.h>
#include <sys/systm.h>
#include <sys/hakios.xnu.h>
#include "hakios.exynos_gpio.h"
#include "hakios.exynos_camera_hw.h"

/*
 * Two camera drivers share the configuration symbol EXYNOS_CAMERA and the kernel's three entry points: this one (with
 * hakios.ak737x.c and hakios.exynos_camera_rear.c), run on the Galaxy S9, and hakios.exynos_camera_star2.c, Anan Jaser's, run
 * on the Galaxy S9+. A kernel has one of them: the S9+'s configuration (HAKIOS_DEVICE_IS_STAR2LTE, written into
 * dev/hakios.drivers.h by tools/hakios-config.py) compiles this file to nothing, every other one compiles that file to
 * nothing. Bringing the two into one driver waits until both phones can be run (docs/exynos9810-cameras.md).
 */
#ifndef HAKIOS_DEVICE_IS_STAR2LTE

#include "hakios.exynos_camera_rear_internal.h"

/* what hakios.exynos_camera.c calls (it declares them too) */
uint32_t hakios_s9rear_setup(uint32_t ipclk_mhz, int (*say)(const char *, ...), uint32_t also);
bool hakios_s9rear_map(vm_offset_t peric0, vm_offset_t peric1, vm_offset_t cmu_top);
bool hakios_s9rear_look(void);
bool hakios_s9rear_up(void);
void hakios_s9rear_down(void);
struct hakios_hsi2c *hakios_s9rear_bus(uint8_t *addr);
bool hakios_s9rear_mode(void);
struct hakios_hsi2c *hakios_s9rear_lens_bus(void);
void hakios_s9rear_lens_up(void);
void hakios_s9rear_lens_down(void);
void hakios_s9rear_poll(uint64_t frame);
/* ... and what it gives: the rear camera's three supplies on the S2MPB02 (its chip, its one function) */
bool hakios_s9cam_pb02_on(uint32_t which);
void hakios_s9cam_pb02_off(uint32_t which);
#define PB02_VDDAF_COMMON       0
#define PB02_VDDD_18_OIS        1
#define PB02_VDDD_28_OIS        2

/* ---- the S2MPB03 ---- */

#define PB03                    0x56
#define PB03_ID                 0x00
#define PB03_STATUS             0x01
#define PB03_CTRL               0x02
#define PB03_SLEW1              0x0A
#define PB03_SLEW2              0x0B
#define PB03_ON                 0x80
#define PB03_VSEL               0x3f
#define SLEW1_REMOTE_SENSE      0x01            /* LDO2's remote sense: cleared ("disable_ldo2_remote_sense") */
#define SLEW2_MASK              0xf2            /* [7:6] LDO5's slew, [5:4] LDO6's, bit 1 "dram_dsch2" */
#define SLEW2_WANT              0x02

static const struct pb03_ldo {
	const char *name;
	uint8_t reg, vsel;
	bool ois;
} pb03_ldos[] = {
	{ "VDDD_1.0V_CAM (LDO1, 1.025 V)", 0x03, 26, false },
	{ "VDDQ_1.1V_CAM (LDO2, 1.1 V)", 0x04, 32, false },
	{ "VDDIO_1.8V_CAM (LDO3, 1.8 V)", 0x05, 44, false },
	{ "VDDD_RET_1.0V_CAM (LDO4, 1.025 V)", 0x06, 26, false },
	{ "VDDA_2.15V_CAM (LDO5, 2.15 V)", 0x07, 14, false },
	{ "VDDA_2.95V_CAM (LDO6, 2.95 V)", 0x08, 46, false },
	{ "VDD_VM_2.8V_OIS (LDO7, 2.8 V)", 0x09, 40, true },
};
#define VDDD            0
#define VDDQ            1
#define VDDIO           2
#define VDDD_RET        3
#define VDDA_215        4
#define VDDA_295        5
#define VDD_VM_OIS      6
#define NPB03           (sizeof(pb03_ldos) / sizeof(pb03_ldos[0]))

static struct hakios_hsi2c pb03_bus = {
	.name = "cam-s2mpb03",
	.regs_pa = 0x14300000UL,                        /* hsi2c@14300000: USI00 of CMGP (hsi2c34) */
	.usi_mode_pa = 0x14212000UL,                    /* usi@14212000: its mode word ("i2c") */
	.cmu_pa = EXYNOS_CMU_CMGP_PA, .cmu_size = 0x4000,
	/* GATE_CLK_USI_CMGP00, USI_CMGP00 IPCLK and PCLK, its RSTnSYNC */
	.gates = { 0x2008, 0x2090, 0x2094, 0x2068 }, .ngates = 4,
	.qch = 0x3044, .div = 0x1808, .mux = 0x100C,
	.pins_pa = 0,                                   /* gpm0-0 and gpm1-0: a bank each, set in pb03_pins() */
	.ipclk_mhz = 400, .bus_hz = 100000,             /* the device tree gives this bus no speed: Linux's default */
};

/* ---- the sensor's bus ---- */

#define SENSOR                  0x10            /* the device tree's (fimc-is-2l3@10, reg = <16>): 7 bits */
#define MODEL_2L3               0x20C3

struct hakios_hsi2c sensor_bus = {
	.name = "cam-2l3",
	.regs_pa = 0x10860000UL,                        /* hsi2c@10860000: I2C_CAM0 of PERIC1 (hsi2c0) */
	.usi_mode_pa = 0,                               /* an HSI2C of its own: no USI block, no mode word */
	.cmu_pa = EXYNOS_CMU_PERIC1_PA, .cmu_size = 0x4000,
	/* GATE_CLK_PERIC1_I2C_CAM0, RSTNSYNC_CLK_PERIC1_I2C_CAM0, I2C_CAM0 IPCLK, I2C_CAM0 PCLK */
	.gates = { 0x2020, 0x2004, 0x2060, 0x2064 }, .ngates = 4,
	.qch = 0x3008, .div = 0x1800, .mux = 0x0120,    /* QCH_CON_I2C_CAM0_QCH; DIV_CLK_PERIC1_I2C_CAM0 */
	.pins_pa = EXYNOS_GPIO_PERIC1_PA + 0x60,        /* gpc0: SCL pin 0, SDA pin 1, function 2 */
	.pins_mask = 0xffu, .pins_want = 0x22u,
	.ipclk_mhz = 400, .bus_hz = 400000,             /* clock-frequency = <400000> */
};

/* ---- pins and the clock ---- */

#define GPG2                    0x0C0           /* PERIC0: the reset, pin 6 */
#define GPC1                    0x080           /* PERIC1: MCLK0, pin 4 */
#define RESET_PIN               6
#define MCLK_PIN                4
#define PIN_PUD                 8               /* a bank's pull register: a nibble a pin, 0 none, 1 down, 3 up */
#define CMGP_GPIO_PA            0x14220000UL    /* gpm0 at +0x000, gpm1 at +0x020 */

#define CIS0_MUX                0x1018          /* CMU_TOP: [0]: 0 OSCCLK */
#define CIS0_DIV                0x1814          /* [4:0]: the ratio less one */
#define CIS0_GATE               0x2018          /* bit 20 manual, bit 21 on */
#define CIS0_QCH                0x3004          /* DMYQCH_CON_DFTMUX_TOP_QCH_CIS_CLK0 */
#define GATE_MANUAL             (1u << 20)
#define GATE_ON                 (1u << 21)
int (*say)(const char *, ...);
uint32_t cam_rear, cam_rear_ois = 0, cam_rear_ois_mode, cam_rear_ap;
uint8_t sensor_addr = SENSOR;
static vm_offset_t peric0, peric1, cmu_top, cmgp_gpio;
static uint8_t pb03_found[NPB03], slew_found[2];
static bool pb03_mine[NPB03], pb02_mine[3];
static bool pb03_broken;                /* a write did not read back: no more writing in this run */
bool looked, powered;
static uint32_t gate_found, mux_found, div_found, qch_found;
static bool clock_mine;
static uint32_t cmgp_con_found[2], cmgp_pud_found[2];
static bool cmgp_pins_mine;

/*
 * The pins are changed through hakios.exynos_gpio.h (a bank by its physical address, under the bank's lock): the banks
 * are shared with other drivers and have no set or clear register. The mappings are for reading the pins back only.
 */
static uint32_t
pb03_get(uint8_t reg, uint8_t *value)
{
	return hakios_hsi2c_read_reg(&pb03_bus, PB03, reg, value, 1);
}

/* what may be written to the S2MPB03: an LDO at the device tree's voltage, on or off; the slew registers' named bits */
static bool
pb03_allowed(uint8_t reg, uint8_t value)
{
	for (uint32_t i = 0; i < NPB03; i++) {
		if (reg == pb03_ldos[i].reg) {
			return (value & PB03_VSEL) == pb03_ldos[i].vsel && (value & 0x40) == (pb03_found[i] & 0x40) &&
			       true;
		}
	}
	if (reg == PB03_SLEW1) {
		return value == (uint8_t)(slew_found[0] & ~SLEW1_REMOTE_SENSE);
	}
	if (reg == PB03_SLEW2) {
		return value == (uint8_t)((slew_found[1] & ~SLEW2_MASK) | SLEW2_WANT);
	}
	return false;
}

/* The only way anything reaches the S2MPB03: a register and a value pb03_allowed() takes; read back; said. */
static bool
pb03_put(uint8_t reg, uint8_t value, const char *name)
{
	uint8_t buf[2] = { reg, value }, back = 0;

	if (pb03_broken || !looked || !pb03_allowed(reg, value)) {
		if (!pb03_broken) {
			say("exynos_camera: rear: S2MPB03 %#x (%s) = %#x refused: not a value this driver writes\n", reg, name, value);
		}
		return false;
	}
	if (hakios_hsi2c_message(&pb03_bus, PB03, false, buf, 2, true) != 0 || pb03_get(reg, &back) != 0 || back != value) {
		say("exynos_camera: rear: S2MPB03 %#x (%s): wrote %#x, read back %#x (bus %#x): no more writing for this run\n",
		    reg, name, value, back, pb03_bus.last_error);
		pb03_broken = true;
		return false;
	}
	say("exynos_camera: rear: S2MPB03 write: %#x = %#x (%s), read back the same\n", reg, value, name);
	return true;
}

static bool
pb03_on(uint32_t i)
{
	uint8_t off = (uint8_t)((pb03_found[i] & 0x40) | pb03_ldos[i].vsel);

	if (pb03_found[i] & PB03_ON) {
		say("exynos_camera: rear: %s was on already (%#x): left as it is\n", pb03_ldos[i].name, pb03_found[i]);
		return true;
	}
	/* the voltage first, off; then on at it */
	if ((pb03_found[i] & PB03_VSEL) != pb03_ldos[i].vsel && !pb03_put(pb03_ldos[i].reg, off, pb03_ldos[i].name)) {
		return false;
	}
	pb03_mine[i] = true;
	if (!pb03_put(pb03_ldos[i].reg, (uint8_t)(PB03_ON | off), pb03_ldos[i].name)) {
		return false;
	}
	spin_us(200);
	return true;
}

static void
pb03_off(uint32_t i)
{
	if (pb03_mine[i]) {
		bool was_broken = pb03_broken;

		pb03_broken = false;    /* switching off is always tried */
		if (pb03_put(pb03_ldos[i].reg, (uint8_t)((pb03_found[i] & 0x40) | pb03_ldos[i].vsel), pb03_ldos[i].name)) {
			pb03_mine[i] = false;
		}
		pb03_broken = pb03_broken || was_broken;
	}
}

static bool
pb02_on(uint32_t which)
{
	if (!hakios_s9cam_pb02_on(which)) {
		return false;
	}
	pb02_mine[which] = true;
	return true;
}

static void
pb02_off(uint32_t which)
{
	if (pb02_mine[which]) {
		hakios_s9cam_pb02_off(which);
		pb02_mine[which] = false;
	}
}

/* the S2MPB03's bus pins: gpm0-0 (SCL) and gpm1-0 (SDA) to function 2, no pull ("hsi2c34-bus"); as found at the end */
static void
pb03_pins(bool on)
{
	for (uint32_t b = 0; b < 2; b++) {
		vm_offset_t bank = cmgp_gpio + 0x20 * b;

		if (on) {
			if (!cmgp_pins_mine) {
				cmgp_con_found[b] = rd(bank, 0);
				cmgp_pud_found[b] = rd(bank, PIN_PUD);
			}
			if ((cmgp_con_found[b] & 0xfu) != 2 || (cmgp_pud_found[b] & 0xfu) != 0) {
				/* pin 0's own fields only, from the register as it is now (not the whole of it as it was found) */
				(void)hakios_exynos_gpio_function(CMGP_GPIO_PA + 0x20 * b, 0, 2);
				(void)hakios_exynos_gpio_pull(CMGP_GPIO_PA + 0x20 * b, 0, 0);
			}
		}
	}
	if (on && !cmgp_pins_mine) {
		say("exynos_camera: rear: the S2MPB03's bus pins: gpm0-0 CON %x -> %x, PUD %x -> %x; gpm1-0 CON %x -> %x, PUD %x -> %x "
		    "(function 2, no pull)\n", cmgp_con_found[0], rd(cmgp_gpio, 0), cmgp_pud_found[0], rd(cmgp_gpio, PIN_PUD),
		    cmgp_con_found[1], rd(cmgp_gpio + 0x20, 0), cmgp_pud_found[1], rd(cmgp_gpio + 0x20, PIN_PUD));
		cmgp_pins_mine = true;
	}
}

/*
 * Whether the run's camera is the rear one (cam_rear=1). `also' (cam_switch=1): this file is in use either way, the rear
 * camera being the other one of the run (hakios.exynos_camera.c's side_set()); its boot-args are read as with cam_rear=1.
 */
uint32_t
hakios_s9rear_setup(uint32_t ipclk_mhz, int (*say_fn)(const char *, ...), uint32_t also)
{
	uint32_t addr = 0, first = 0;

	say = say_fn;
	if (PE_parse_boot_argn("cam_rear", &first, sizeof(first)) && first != 0) {
		first = 1;
	}
	if (!first && !also) {
		cam_rear = 0;
		return 0;
	}
	cam_rear = 1;                   /* (here: this file is in use in the run) */
	PE_parse_boot_argn("cam_rear_ois", &cam_rear_ois, sizeof(cam_rear_ois));
	if (cam_rear_ois > 2) {
		cam_rear_ois = 2;
	}
	PE_parse_boot_argn("cam_rear_ois_mode", &cam_rear_ois_mode, sizeof(cam_rear_ois_mode));
	if (cam_rear_ois_mode != 1 && cam_rear_ois_mode != 5) {
		cam_rear_ois_mode = 0;
	}
	PE_parse_boot_argn("cam_rear_ap", &cam_rear_ap, sizeof(cam_rear_ap));
	if (cam_rear_ap != 1 && cam_rear_ap != 15 && cam_rear_ap != 24) {
		cam_rear_ap = 0;
	}
	lens_bus.ipclk_mhz = ipclk_mhz;
	if (PE_parse_boot_argn("cam_rear_addr", &addr, sizeof(addr)) && addr >= 0x08 && addr <= 0x77 &&
	    (addr < 0x50 || addr > 0x57)) {
		sensor_addr = (uint8_t)addr;
	}
	pb03_bus.ipclk_mhz = sensor_bus.ipclk_mhz = ipclk_mhz;
	return first;
}

struct hakios_hsi2c *
hakios_s9rear_bus(uint8_t *addr)
{
	*addr = sensor_addr;
	return &sensor_bus;
}

bool
hakios_s9rear_map(vm_offset_t peric0_va, vm_offset_t peric1_va, vm_offset_t cmu_top_va)
{
	if (!cam_rear) {
		return false;
	}
	if (cmgp_gpio != 0) {
		return true;
	}
	peric0 = peric0_va;
	peric1 = peric1_va;
	cmu_top = cmu_top_va;
	say("exynos_camera: rear: 1: map the two buses (USI00 of CMGP for the S2MPB03, I2C_CAM0 of PERIC1 for the sensor) and "
	    "CMGP's GPIO\n");
	if (!hakios_hsi2c_map(&pb03_bus, say) || !hakios_hsi2c_map(&sensor_bus, say)) {
		return false;
	}
	cmgp_gpio = ml_io_map(CMGP_GPIO_PA, 0x1000);
	return cmgp_gpio != 0;
}

static void
look_pins(const char *when)
{
	say("exynos_camera: rear: %s: reset gpg2-6 CON %x DAT %u; MCLK0 gpc1-4 CON %x DAT %u PUD %x; bus gpc0-0/1 CON %x %x PUD "
	    "%x %x\n", when, (rd(peric0 + GPG2, 0) >> (4 * RESET_PIN)) & 0xf, (rd(peric0 + GPG2, 4) >> RESET_PIN) & 1,
	    (rd(peric1 + GPC1, 0) >> (4 * MCLK_PIN)) & 0xf, (rd(peric1 + GPC1, 4) >> MCLK_PIN) & 1,
	    (rd(peric1 + GPC1, PIN_PUD) >> (4 * MCLK_PIN)) & 0xf, rd(peric1 + GPC0, 0) & 0xf, (rd(peric1 + GPC0, 0) >> 4) & 0xf,
	    rd(peric1 + GPC0, PIN_PUD) & 0xf, (rd(peric1 + GPC0, PIN_PUD) >> 4) & 0xf);
}

/* step 1's reads: the pins, CIS_CLK0, the S2MPB03's ID, its seven LDOs and two slew registers as found */
bool
hakios_s9rear_look(void)
{
	uint8_t id = 0, status = 0, ctrl = 0;

	if (!cam_rear || cmgp_gpio == 0) {
		return false;
	}
	look_pins("1");
	say("exynos_camera: rear: 1: CIS_CLK0: mux %x, divider %x, gate %x, Q-channel %x\n", rd(cmu_top, CIS0_MUX),
	    rd(cmu_top, CIS0_DIV), rd(cmu_top, CIS0_GATE), rd(cmu_top, CIS0_QCH));
	hakios_hsi2c_power(&pb03_bus);
	pb03_pins(true);
	hakios_hsi2c_reset(&pb03_bus);
	if (pb03_get(PB03_ID, &id) != 0) {
		say("exynos_camera: rear: 1: the S2MPB03 does not answer at %#x (%x)\n", PB03, pb03_bus.last_error);
		return false;
	}
	(void)pb03_get(PB03_STATUS, &status);
	(void)pb03_get(PB03_CTRL, &ctrl);
	say("exynos_camera: rear: 1: S2MPB03 ID %#x, status %#x, control %#x\n", id, status, ctrl);
	for (uint32_t i = 0; i < NPB03; i++) {
		if (pb03_get(pb03_ldos[i].reg, &pb03_found[i]) != 0) {
			say("exynos_camera: rear: 1: %s cannot be read (%x)\n", pb03_ldos[i].name, pb03_bus.last_error);
			return false;
		}
		say("exynos_camera: rear: 1: %s: %#x (%s, voltage code %u, the device tree's %u)\n", pb03_ldos[i].name,
		    pb03_found[i], (pb03_found[i] & PB03_ON) ? "on" : "off", pb03_found[i] & PB03_VSEL, pb03_ldos[i].vsel);
	}
	if (pb03_get(PB03_SLEW1, &slew_found[0]) != 0 || pb03_get(PB03_SLEW2, &slew_found[1]) != 0) {
		say("exynos_camera: rear: 1: the slew registers cannot be read (%x)\n", pb03_bus.last_error);
		return false;
	}
	say("exynos_camera: rear: 1: LDO_SLEW1 %#x (bit 0, LDO2's remote sense: the device tree wants 0), LDO_SLEW2 %#x (the "
	    "device tree wants bit 1 set, [7:4] 0)\n", slew_found[0], slew_found[1]);
	looked = true;
	return true;
}

static void
clock_on(void)
{
	gate_found = rd(cmu_top, CIS0_GATE);
	mux_found = rd(cmu_top, CIS0_MUX);
	div_found = rd(cmu_top, CIS0_DIV);
	qch_found = rd(cmu_top, CIS0_QCH);
	if ((mux_found & 1) != 0 || (div_found & 0x1f) != 0) {
		wr(cmu_top, CIS0_MUX, mux_found & ~1u);
		wr(cmu_top, CIS0_DIV, div_found & ~0x1fu);
	}
	wr(cmu_top, CIS0_QCH, qch_found | 3);
	wr(cmu_top, CIS0_GATE, gate_found | GATE_MANUAL | GATE_ON);
	clock_mine = true;
	say("exynos_camera: rear: 2: CIS_CLK0: mux %x -> %x, divider %x -> %x, gate %x -> %x (26 MHz from OSCCLK)\n", mux_found,
	    rd(cmu_top, CIS0_MUX), div_found, rd(cmu_top, CIS0_DIV), gate_found, rd(cmu_top, CIS0_GATE));
}

/* The power-down, in the module file's order; only what this run switched on. */
void
hakios_s9rear_down(void)
{
	bool left = false;

	if (!powered) {
		return;
	}
	pb02_off(PB02_VDDAF_COMMON);
	spin_us(10);
	pb03_off(VDDQ);
	pb03_off(VDDD);
	spin_us(10);
	pb03_off(VDDA_295);
	pb03_off(VDDA_215);
	(void)hakios_exynos_gpio_out(EXYNOS_GPIO_PERIC1_PA + GPC1, MCLK_PIN, false);
	(void)hakios_exynos_gpio_pull(EXYNOS_GPIO_PERIC1_PA + GPC1, MCLK_PIN, 1);
	(void)hakios_exynos_gpio_out(EXYNOS_GPIO_PERIC0_PA + GPG2, RESET_PIN, false);
	spin_us(10);
	(void)hakios_exynos_gpio_function(EXYNOS_GPIO_PERIC1_PA + GPC0, 0, 0);
	(void)hakios_exynos_gpio_function(EXYNOS_GPIO_PERIC1_PA + GPC0, 1, 0);
	(void)hakios_exynos_gpio_pull(EXYNOS_GPIO_PERIC1_PA + GPC0, 0, 0);
	(void)hakios_exynos_gpio_pull(EXYNOS_GPIO_PERIC1_PA + GPC0, 1, 0);
	pb02_off(PB02_VDDD_28_OIS);
	pb03_off(VDD_VM_OIS);
	pb02_off(PB02_VDDD_18_OIS);
	pb03_off(VDDD_RET);
	spin_us(100);
	pb03_off(VDDIO);
	if (clock_mine) {
		wr(cmu_top, CIS0_GATE, gate_found);
		wr(cmu_top, CIS0_QCH, qch_found);
		wr(cmu_top, CIS0_DIV, div_found);
		wr(cmu_top, CIS0_MUX, mux_found);
		clock_mine = false;
	}
	powered = false;
	for (uint32_t i = 0; i < NPB03; i++) {
		left = left || pb03_mine[i];
	}
	say("exynos_camera: rear: powered down: MCLK and reset low, the bus pins inputs, the S2MPB03's LDOs and the S2MPB02's "
	    "three %s; CIS_CLK0's gate %x again\n", (left || pb02_mine[0] || pb02_mine[1] || pb02_mine[2]) ?
	    "NOT ALL OFF (a write failed)" : "off as found", gate_found);
}

static uint32_t
sensor_get(uint16_t reg, uint8_t *buf, uint32_t len)
{
	uint8_t address[2] = { (uint8_t)(reg >> 8), (uint8_t)reg };
	uint32_t error = hakios_hsi2c_message(&sensor_bus, sensor_addr, false, address, 2, false);

	return error ? error : hakios_hsi2c_message(&sensor_bus, sensor_addr, true, buf, len, true);
}

/* the bus scanned, reads only (a one-byte read at each address): who is there when the sensor does not answer */
static void
bus_scan(void)
{
	char list[3 * 112 + 1];
	uint32_t n = 0, len = 0;
	uint8_t b;

	list[0] = 0;
	for (uint8_t a = 0x08; a <= 0x77; a++) {
		if (hakios_hsi2c_message(&sensor_bus, a, true, &b, 1, true) == 0) {
			n++;
			len += (uint32_t)snprintf(list + len, sizeof(list) - len, " %02x", a);
		}
	}
	say("exynos_camera: rear: 2: the bus scanned (a one-byte read at 0x08-0x77, nothing written): %u address(es) answer%s\n",
	    n, n ? list : ": none");
	say("exynos_camera: rear: 2: the sensor's HSI2C (0x10860000): CTL %x CONF %x INT_STAT %x TRANS_STATUS %x TIMING_FS3 %x; "
	    "CMU_PERIC1: divider %x, gates %x %x %x %x, Q-channel %x; %llu transfers, %llu errors, the last %x\n",
	    rd(sensor_bus.regs, 0x00), rd(sensor_bus.regs, 0x40), rd(sensor_bus.regs, 0x24), rd(sensor_bus.regs, 0x50),
	    rd(sensor_bus.regs, 0x68), rd(sensor_bus.cmu, sensor_bus.div), rd(sensor_bus.cmu, sensor_bus.gates[0]),
	    rd(sensor_bus.cmu, sensor_bus.gates[1]), rd(sensor_bus.cmu, sensor_bus.gates[2]),
	    rd(sensor_bus.cmu, sensor_bus.gates[3]), rd(sensor_bus.cmu, sensor_bus.qch), sensor_bus.transfers,
	    sensor_bus.errors, sensor_bus.last_error);
}

/* step 2: the rear camera's power-up in Android's order, and its ID read; false (and powered down) if it does not answer */
bool
hakios_s9rear_up(void)
{
	uint8_t model[2] = { 0, 0 }, revision = 0, frames = 0, mode = 0;
	uint32_t error, id;

	if (!cam_rear || !looked) {
		return false;
	}
	for (uint32_t i = 0; i < NPB03; i++) {
		if ((pb03_found[i] & PB03_ON) && (pb03_found[i] & PB03_VSEL) != pb03_ldos[i].vsel) {
			say("exynos_camera: rear: 2: %s is on at another voltage: someone else has it; nothing is written\n",
			    pb03_ldos[i].name);
			return false;
		}
	}
	say("exynos_camera: rear: 2: the rear camera's power-up (Android's order for star: VDDD_RET, VDDA 2.95, VDDA 2.15, VDDD, "
	    "VDDAF_COMMON, VDDIO, VDDQ, then the OIS controller's three: VDDD_1.8V_OIS, VDD_VM_2.8V_OIS, VDDD_2.8V_OIS)\n");
	powered = true;
	/* what Linux's S2MPB03 driver sets once from the device tree, where it is not so already */
	if ((slew_found[0] & SLEW1_REMOTE_SENSE) != 0 &&
	    !pb03_put(PB03_SLEW1, (uint8_t)(slew_found[0] & ~SLEW1_REMOTE_SENSE), "LDO_SLEW1: LDO2's remote sense off")) {
		goto fail;
	}
	if ((slew_found[1] & SLEW2_MASK) != SLEW2_WANT &&
	    !pb03_put(PB03_SLEW2, (uint8_t)((slew_found[1] & ~SLEW2_MASK) | SLEW2_WANT), "LDO_SLEW2: the device tree's")) {
		goto fail;
	}
	clock_on();
	(void)hakios_exynos_gpio_out(EXYNOS_GPIO_PERIC0_PA + GPG2, RESET_PIN, false);
	if (!pb03_on(VDDD_RET) || !pb03_on(VDDA_295) || !pb03_on(VDDA_215) || !pb03_on(VDDD) ||
	    !pb02_on(PB02_VDDAF_COMMON) || !pb03_on(VDDIO) || !pb03_on(VDDQ)) {
		goto fail;
	}
	spin_us(1000);
	{
		if (!pb02_on(PB02_VDDD_18_OIS)) {
			goto fail;
		}
		spin_us(100);
		if (!pb03_on(VDD_VM_OIS) || !pb02_on(PB02_VDDD_28_OIS)) {
			goto fail;
		}
		spin_us(1000);
	}
	hakios_hsi2c_power(&sensor_bus);        /* "on_i2c": the pins to function 2 (and the bus's clocks) ... */
	(void)hakios_exynos_gpio_pull(EXYNOS_GPIO_PERIC1_PA + GPC0, 0, 3);          /* ... with their pull-ups, as the device tree's hsi2c0-bus has them */
	(void)hakios_exynos_gpio_pull(EXYNOS_GPIO_PERIC1_PA + GPC0, 1, 3);
	hakios_hsi2c_reset(&sensor_bus);
	(void)hakios_exynos_gpio_pull(EXYNOS_GPIO_PERIC1_PA + GPC1, MCLK_PIN, 0);
	(void)hakios_exynos_gpio_function(EXYNOS_GPIO_PERIC1_PA + GPC1, MCLK_PIN, 2);
	delay_for_interval(1500, NSEC_PER_USEC);
	(void)hakios_exynos_gpio_out(EXYNOS_GPIO_PERIC0_PA + GPG2, RESET_PIN, true);
	delay_for_interval(10, NSEC_PER_MSEC);
	look_pins("2");

	error = sensor_get(0x0000, model, 2);
	if (error != 0) {
		say("exynos_camera: rear: 2: the sensor does not answer at %#x (%x): 20 ms more, and again\n", sensor_addr, error);
		delay_for_interval(20, NSEC_PER_MSEC);
		error = sensor_get(0x0000, model, 2);
	}
	if (error != 0) {
		say("exynos_camera: rear: 2: the sensor does not answer at %#x (%x)\n", sensor_addr, error);
		bus_scan();
		goto fail;
	}
	(void)sensor_get(0x0002, &revision, 1);
	(void)sensor_get(0x0005, &frames, 1);
	(void)sensor_get(0x0100, &mode, 1);
	id = (uint32_t)((model[0] << 8) | model[1]);
	say("exynos_camera: rear: 2: THE SENSOR ANSWERS at %#x: model ID %#06x (%s), revision %#x, frame count %u, mode_select "
	    "%#x (0: standby)\n", sensor_addr, id, id == MODEL_2L3 ? "a Samsung S5K2L3" : "NOT the S5K2L3's 0x20c3", revision,
	    frames, mode);
	return true;
fail:
	hakios_s9rear_down();
	return false;
}

#endif /* HAKIOS_DEVICE_IS_STAR2LTE */
