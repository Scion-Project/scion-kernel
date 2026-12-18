#define HAKIOS_SOC_FIXED
/*
 * hakios.exynos_camera_star2_rear.c: the rear camera (S5K2L3): its blocks, pins, bus, rails, CIS_CLK0, power-up and
 * -down, its boot probe; a raw frame looked at (its mode: hakios.exynos_camera_star2_mode.c). One file of the Galaxy
 * S9+'s camera driver (original port by Anan Jaser): hakios.exynos_camera_star2.c says what the driver does,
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

#define VDDAF_COMMON    4
#define OIS_1V8         5
#define OIS_2V8         6
static struct hakios_hsi2c rear_pmic_bus = {
	.name = "cam-s2mpb03", .regs_pa = 0x14300000,
	.usi_mode_pa = 0x14212000,       /* SYSREG_CMGP: USI_CMGP00 protocol selector */
	.cmu_pa = EXYNOS_CMU_CMGP_PA, .cmu_size = 0x4000,
	/* GATE_CLK_USI_CMGP00, its IPCLK/PCLK and reset synchronizer. */
	.gates = { 0x2008, 0x2090, 0x2094, 0x2068 }, .ngates = 4,
	.qch = 0x3044, .div = 0x1808, .mux = 0x100c,
	/* GPM0-0 and GPM1-0 are separate banks of CMGP's GPIO (0x14220000 + 0x000, + 0x020): rear_pins() sets them */
	.pins_pa = 0, .ipclk_mhz = 400, .bus_hz = 400000,
};
#define CIS0_MUX        0x1018
#define CIS0_DIV        0x1814
#define CIS0_GATE       0x2018
#define CIS0_QCH        0x3004

/*
 * ---- Star2's rear camera: its supplies, its pins, its setfile ----
 *
 * Apollo's fimc-is-device-module-2l3.c (power_seq_id 1, the star2 boards), GPIO_SCENARIO_ON: the reset low; on the
 * S2MPB03 (0x56 on hsi2c@14300000, USI_CMGP00): VDDD_RET 1.025 V, VDDA 2.95 V, VDDA 2.15 V, VDDD 1.025 V; the S2MPB02's
 * VDDAF_COMMON 3.3 V (LDO14); VDDIO 1.8 V, VDDQ 1.1 V and 1 ms; the bus pins to I2C ("on_i2c": gpc0-0/1 function 2 with
 * their pull-ups, pud 3); MCLK0 out on gpc1-4 (function 2), 1.5 ms; the reset high. OFF: VDDAF_COMMON, VDDQ, VDDD, VDDA
 * 2.95 V, VDDA 2.15 V, MCLK0's pin low, the reset low, the bus pins inputs, VDDD_RET, VDDIO. The OIS, the lens motor,
 * the aperture and the telephoto camera (3M3) are not powered: the sensor alone. The S2MPB03's LDOn_CTRL is register
 * 2 + n, bit 7 on, [5:0] the voltage (s2mpb03.c: LDO1, 2 and 4 from 700 mV in 12.5 mV steps, 3 from 700 mV in 25 mV,
 * 5-7 from 1.8 V in 25 mV). Every write is read back; a rail found on at another voltage is someone else's, and
 * nothing is written. Its bus's pins (gpm0-0, gpm1-0 of CMGP's GPIO at 0x14220000, function 2: hsi2c34-bus) are set
 * if the boot did not leave them so.
 *
 * The setfile: Reset_TnP, Global and mode 14's table (2016 x 1512 at 30, PD_NONE), of setfile A for revisions
 * 0xA2-0xA4 and of setfile B for 0xA5 (sensor_2l3_cis_select_setfile), from hakios.s5k2l3_setfiles.h. Stream on is
 * 0x0100 = 0x0103 in 16 bits (streaming, the picture mirrored and flipped: sensor_2l3_cis_stream_on), off 0x0100 = 0.
 * No group hold (USE_GROUP_PARAM_HOLD 0 in fimc-is-cis-2l3.h).
 */
#define S2MPB03                 0x56
#define S2MPB03_ID              0x00
#define S2MPB03_ON              0x80
#define CMGP_GPIO_PA            0x14220000ULL   /* pinctrl@14220000: gpm0 at +0x000, gpm1 at +0x020 (CON, DAT, PUD) */
#define REAR_RESET_PIN          6               /* gpg2-6 */

static const struct rear_rail {
	const char *name;
	uint8_t reg, value;
	uint32_t after_us;
} rear_rails[] = {
	{ "VDDD_RET_1.0V_CAM (LDO4, 1.025 V)", 0x06, 0x9a, 200 },
	{ "VDDA_2.95V_CAM (LDO6)", 0x08, 0xae, 200 },
	{ "VDDA_2.15V_CAM (LDO5)", 0x07, 0x8e, 200 },
	{ "VDDD_1.0V_CAM (LDO1, 1.025 V)", 0x03, 0x9a, 200 },
	{ "VDDIO_1.8V_CAM (LDO3)", 0x05, 0xac, 200 },
	{ "VDDQ_1.1V_CAM (LDO2)", 0x04, 0xa0, 1000 },
};
#define NREAR_RAILS             (sizeof(rear_rails) / sizeof(rear_rails[0]))
#define RAIL_VDDD_RET           0
#define RAIL_VDDA295            1
#define RAIL_VDDA215            2
#define RAIL_VDDD               3
#define RAIL_VDDIO              4
#define RAIL_VDDQ               5

static uint8_t rear_found[NREAR_RAILS];
static bool rear_mine[NREAR_RAILS];
static bool rear_mapped, rear_pmic_broken;
static vm_offset_t cmgp_gpio;
static uint32_t c0_found[4];            /* CIS_CLK0's mux, divider, gate and Q-channel as found */
static bool c0_mine;
uint32_t rear_rev;                      /* the sensor's revision, 0x0002 */
uint32_t rear_ispdiv;            /* the rear stream's CLKCMU_ISPPRE_BUS divider (0: 466 MHz) */
uint32_t rear_tp;                /* the sensor's test pattern instead of its picture (0: none) */

static bool
rear_map(void)
{
	if (rear_mapped) {
		return true;
	}
	cmgp_gpio = ml_io_map(CMGP_GPIO_PA, 0x1000);
	if (cmgp_gpio == 0 || !hakios_hsi2c_map(&rear_pmic_bus, say) || !hakios_hsi2c_map(&rear_bus, say)) {
		say("exynos_camera: rear: CMGP's GPIO or a bus could not be mapped\n");
		return false;
	}
	rear_mapped = true;
	return true;
}

/* the pins as they are, for the log */
static void
rear_pins_look(const char *when)
{
	say("exynos_camera: rear: %s: gpm0-0/gpm1-0 (S2MPB03 SCL/SDA) CON %x %x PUD %x %x; gpc0 (the sensor's bus) CON %x DAT "
	    "%x PUD %x; MCLK0 gpc1-4 CON %x; reset gpg2-6 CON %x DAT %u\n", when, rd(cmgp_gpio, 0x000) & 0xf,
	    rd(cmgp_gpio, 0x020) & 0xf, rd(cmgp_gpio, 0x008) & 0xf, rd(cmgp_gpio, 0x028) & 0xf, rd(peric1 + GPC0, 0) & 0xff,
	    rd(peric1 + GPC0, 4) & 3, rd(peric1 + GPC0, 8) & 0xff, (rd(peric1 + GPC1, 0) >> (4 * REAR_MCLK_PIN)) & 0xf,
	    (rd(peric0 + GPG2, 0) >> (4 * REAR_RESET_PIN)) & 0xf, (rd(peric0 + GPG2, 4) >> REAR_RESET_PIN) & 1);
}

/* a bus's controller as it stands, for the log, when a transfer failed */
void
rear_bus_look(struct hakios_hsi2c *b)
{
	vm_offset_t r = b->regs;

	say("exynos_camera: rear: %s: CTL %x FIFO_CTL %x INT_STAT %x FIFO_STAT %x CONF %x TIMEOUT %x TRANS_STATUS %x FS1 %x FS2 "
	    "%x FS3 %x USI_CON %x; %s %x; %llu transfers, %llu errors, the last %x (INT_STAT: 0x100 abort, 0x200 no ack, 0x400 "
	    "no device, 0x800 time-out; 1 late)\n", b->name, rd(r, 0x00), rd(r, 0x04), rd(r, 0x24), rd(r, 0x30), rd(r, 0x40),
	    rd(r, 0x48), rd(r, 0x50), rd(r, 0x60), rd(r, 0x64), rd(r, 0x68), rd(r, 0xC4), b->usi ? "USI mode" : "no USI",
	    b->usi ? *(volatile uint32_t *)b->usi : 0, b->transfers, b->errors, b->last_error);
}

static uint32_t
rear_pmic_get(uint8_t reg, uint8_t *value)
{
	uint32_t error = hakios_hsi2c_read_reg(&rear_pmic_bus, S2MPB03, reg, value, 1);

	if (error != 0) {
		say("exynos_camera: rear: the S2MPB03's register %#x cannot be read (%#x)\n", reg, error);
	}
	return error;
}

/* a rail: on at Apollo's voltage, or back as it was found; read back */
static bool
rear_rail_put(uint32_t i, bool on)
{
	uint8_t value = on ? rear_rails[i].value : rear_found[i], buf[2] = { rear_rails[i].reg, value }, back = 0;
	uint32_t error;

	if (rear_pmic_broken) {
		return false;
	}
	error = hakios_hsi2c_message(&rear_pmic_bus, S2MPB03, false, buf, 2, true);
	if (error == 0) {
		error = hakios_hsi2c_read_reg(&rear_pmic_bus, S2MPB03, rear_rails[i].reg, &back, 1);
	}
	if (error != 0 || back != value) {
		say("exynos_camera: rear: %s: wrote %#x, read back %#x (error %#x): no more writing to the S2MPB03 this run\n",
		    rear_rails[i].name, value, back, error);
		rear_pmic_broken = true;
		return false;
	}
	return true;
}

static bool
rear_rail_on(uint32_t i)
{
	if (rear_found[i] & S2MPB03_ON) {
		say("exynos_camera: rear: %s was on already (%#x): left as it is\n", rear_rails[i].name, rear_found[i]);
		return true;
	}
	rear_mine[i] = true;
	if (!rear_rail_put(i, true)) {
		return false;
	}
	say("exynos_camera: rear: %s on (%#x)\n", rear_rails[i].name, rear_rails[i].value);
	spin_us(rear_rails[i].after_us);
	return true;
}

static void
rear_rail_off(uint32_t i)
{
	if (rear_mine[i]) {
		bool was = rear_pmic_broken;

		rear_pmic_broken = false;       /* switching off is always tried */
		if (rear_rail_put(i, false)) {
			rear_mine[i] = false;
		}
		rear_pmic_broken = rear_pmic_broken || was;
	}
}

/* CIS_CLK0 (MCLK0) at 26 MHz: OSCCLK, undivided, gated on, as clock_on() does CIS_CLK1 */
void
clock0_on(void)
{
	c0_found[0] = rd(cmu_top, CIS0_MUX);
	c0_found[1] = rd(cmu_top, CIS0_DIV);
	c0_found[2] = rd(cmu_top, CIS0_GATE);
	c0_found[3] = rd(cmu_top, CIS0_QCH);
	if ((c0_found[0] & 1) != 0 || (c0_found[1] & 0x1f) != 0) {
		wr(cmu_top, CIS0_MUX, c0_found[0] & ~1u);
		wr(cmu_top, CIS0_DIV, c0_found[1] & ~0x1fu);
	}
	wr(cmu_top, CIS0_QCH, c0_found[3] | 3);
	wr(cmu_top, CIS0_GATE, c0_found[2] | GATE_MANUAL | GATE_ON);
	c0_mine = true;
	say("exynos_camera: rear: CIS_CLK0: mux %x -> %x, divider %x -> %x, gate %x -> %x (26 MHz from OSCCLK)\n", c0_found[0],
	    rd(cmu_top, CIS0_MUX), c0_found[1], rd(cmu_top, CIS0_DIV), c0_found[2], rd(cmu_top, CIS0_GATE));
}

void
clock0_off(void)
{
	if (c0_mine) {
		wr(cmu_top, CIS0_GATE, c0_found[2]);
		wr(cmu_top, CIS0_QCH, c0_found[3]);
		wr(cmu_top, CIS0_DIV, c0_found[1]);
		wr(cmu_top, CIS0_MUX, c0_found[0]);
		c0_mine = false;
	}
}

/* the power-down, in Apollo's GPIO_SCENARIO_OFF order; only what this run switched on */
void
rear_down(void)
{
	if (!rear_mapped) {
		return;
	}
	ldo_off(VDDAF_COMMON);
	rear_rail_off(RAIL_VDDQ);
	rear_rail_off(RAIL_VDDD);
	rear_rail_off(RAIL_VDDA295);
	rear_rail_off(RAIL_VDDA215);
	(void)hakios_exynos_gpio_out(GPIO_PERIC1_PA + GPC1, REAR_MCLK_PIN, false);
	(void)hakios_exynos_gpio_out(GPIO_PERIC0_PA + GPG2, REAR_RESET_PIN, false);
	spin_us(10);
	/* "off_i2c" (hsi2c0-bus-in): the two pins inputs, no pull */
	(void)hakios_exynos_gpio_field(GPIO_PERIC1_PA + GPC0, 0, 0xffu, 0);
	(void)hakios_exynos_gpio_field(GPIO_PERIC1_PA + GPC0, 8, 0xffu, 0);
	ldo_off(OIS_2V8);
	ldo_off(OIS_1V8);
	rear_rail_off(RAIL_VDDD_RET);
	rear_rail_off(RAIL_VDDIO);
	clock0_off();
	powered = false;
	{
		bool left = mine[VDDAF_COMMON];

		for (uint32_t i = 0; i < NREAR_RAILS; i++) {
			left = left || rear_mine[i];
		}
		say("exynos_camera: rear: powered down: MCLK0 and the reset low, the bus pins inputs, the rails %s; CIS_CLK0 as "
		    "found\n", left ? "NOT ALL OFF (a write failed)" : "back as found");
	}
}

/* the rear camera up in Apollo's order and its model ID read; false (and powered down) if anything does not answer */
bool
rear_up(void)
{
	uint8_t id = 0, model[2] = { 0 }, rev = 0, frames = 0;
	uint32_t error;

	if (rear_pmic_broken || broken) {
		say("exynos_camera: rear: not powered: a PMIC write did not read back earlier in this run\n");
		return false;
	}
	if (!rear_map()) {
		return false;
	}
	rear_pins_look("as found");
	if ((rd(cmgp_gpio, 0x000) & 0xf) != 2 || (rd(cmgp_gpio, 0x020) & 0xf) != 2) {
		say("exynos_camera: rear: the S2MPB03's bus pins are not on I2C (function 2): set so, without pulls (hsi2c34-bus)\n");
		(void)hakios_exynos_gpio_pull(CMGP_GPIO_PA, 0, 0);
		(void)hakios_exynos_gpio_pull(CMGP_GPIO_PA + 0x020, 0, 0);
		(void)hakios_exynos_gpio_function(CMGP_GPIO_PA, 0, 2);
		(void)hakios_exynos_gpio_function(CMGP_GPIO_PA + 0x020, 0, 2);
	}
	hakios_hsi2c_power(&rear_pmic_bus);
	hakios_hsi2c_reset(&rear_pmic_bus);
	if (rear_pmic_get(S2MPB03_ID, &id) != 0) {
		say("exynos_camera: rear: THE S2MPB03 DOES NOT ANSWER at %#x: nothing written\n", S2MPB03);
		rear_bus_look(&rear_pmic_bus);
		return false;
	}
	for (uint32_t i = 0; i < NREAR_RAILS; i++) {
		if (rear_pmic_get(rear_rails[i].reg, &rear_found[i]) != 0) {
			rear_bus_look(&rear_pmic_bus);
			return false;
		}
		if ((rear_found[i] & S2MPB03_ON) && rear_found[i] != rear_rails[i].value) {
			say("exynos_camera: rear: %s is on at another voltage (%#x, Apollo's %#x): someone else has it; nothing "
			    "written\n", rear_rails[i].name, rear_found[i], rear_rails[i].value);
			return false;
		}
	}
	if ((found[VDDAF_COMMON] & LDO_ON) && (found[VDDAF_COMMON] & LDO_VSEL) != ldos[VDDAF_COMMON].vsel) {
		say("exynos_camera: rear: VDDAF_COMMON_CAM is on at another voltage (%#x): nothing written\n", found[VDDAF_COMMON]);
		return false;
	}
	say("exynos_camera: rear: S2MPB03 ID %#x; LDO4 %#x, LDO6 %#x, LDO5 %#x, LDO1 %#x, LDO3 %#x, LDO2 %#x as found; S2MPB02 "
	    "LDO14 %#x\n", id, rear_found[0], rear_found[1], rear_found[2], rear_found[3], rear_found[4], rear_found[5],
	    found[VDDAF_COMMON]);
	powered = true;
	(void)hakios_exynos_gpio_out(GPIO_PERIC0_PA + GPG2, REAR_RESET_PIN, false);
	for (uint32_t i = 0; i < NREAR_RAILS; i++) {
		if (i == RAIL_VDDIO && !ldo_on(VDDAF_COMMON)) {
			goto fail;
		}
		if (!rear_rail_on(i)) {
			goto fail;
		}
	}
	/* the OIS controller's logic supplies (Apollo: after VDDQ, 1.8 V then 2.8 V), unless someone has them elsewhere */
	for (uint32_t i = OIS_1V8; i <= OIS_2V8; i++) {
		if ((found[i] & LDO_ON) && (found[i] & LDO_VSEL) != ldos[i].vsel) {
			say("exynos_camera: rear: %s is on at another voltage (%#x): left alone\n", ldos[i].name, found[i]);
		} else if (!ldo_on(i)) {
			goto fail;
		}
		spin_us(i == OIS_2V8 ? 1000 : 100);
	}
	/* "on_i2c" (hsi2c0-bus): the bus's clocks, the pins to function 2, and their pull-ups (pud 3), which
	 * hakios_hsi2c_power() would leave off */
	hakios_hsi2c_power(&rear_bus);
	(void)hakios_exynos_gpio_field(GPIO_PERIC1_PA + GPC0, 8, 0xffu, 0x33u);
	hakios_hsi2c_reset(&rear_bus);
	clock0_on();
	(void)hakios_exynos_gpio_function(GPIO_PERIC1_PA + GPC1, REAR_MCLK_PIN, 2);
	spin_us(1500);
	(void)hakios_exynos_gpio_out(GPIO_PERIC0_PA + GPG2, REAR_RESET_PIN, true);
	delay_for_interval(10, NSEC_PER_MSEC);
	rear_pins_look("powered");
	error = sensor_get(0x0000, model, 2);
	if (error != 0) {
		say("exynos_camera: rear: the S5K2L3 does not answer at %#x (%#x): 20 ms more, and again\n", rear_addr, error);
		delay_for_interval(20, NSEC_PER_MSEC);
		error = sensor_get(0x0000, model, 2);
	}
	if (error != 0) {
		say("exynos_camera: rear: THE S5K2L3 DOES NOT ANSWER at %#x (%#x)\n", rear_addr, error);
		rear_bus_look(&rear_bus);
		goto fail;
	}
	(void)sensor_get(0x0002, &rev, 1);
	(void)sensor_get(0x0005, &frames, 1);
	rear_rev = rev;
	say("exynos_camera: rear: THE S5K2L3 ANSWERS: model ID %#06x, revision %#x (setfile %s), frame count %u\n",
	    (model[0] << 8) | model[1], rev, rev >= 0xA2 && rev <= 0xA4 ? "A" : rev == 0xA5 ? "B" : "NONE in Apollo", frames);
	return true;
fail:
	rear_down();
	return false;
}

/*
 * What a raw frame of the ring holds, for the log: the middle 64 x 64 pixels as the WDMA wrote them (16 bits a pixel),
 * their 10-bit values' least, most and mean, how many words have bits above [9:0] (a frame MSB-aligned or packed
 * otherwise would), the eight words at the start of the middle line, and the mean of each of the 2x2 cell's places
 */
void
raw_look(int slot, uint64_t frame_no)
{
	vm_offset_t raw = buffer + (uint64_t)slot * SLOT_BYTES;
	uint32_t lo = 0xffff, hi = 0, high_bits = 0, y0 = FRAME_H / 2 - 32, x0 = FRAME_W / 2 - 32;
	uint64_t sum = 0, place[4] = { 0, 0, 0, 0 };
	const volatile uint16_t *mid = (const volatile uint16_t *)(raw + (uint64_t)(FRAME_H / 2) * LINE_BYTES);

	for (uint32_t y = y0; y < y0 + 64; y++) {
		const volatile uint16_t *row = (const volatile uint16_t *)(raw + (uint64_t)y * LINE_BYTES);

		for (uint32_t x = x0; x < x0 + 64; x++) {
			uint16_t w = row[x], v = w & 0x3ff;

			high_bits += (w & 0xfc00) != 0;
			lo = v < lo ? v : lo;
			hi = v > hi ? v : hi;
			sum += v;
			place[(y & 1) * 2 + (x & 1)] += v;
		}
	}
	say("exynos_camera: 7: %s frame %llu, raw middle 64x64: 10-bit %u..%u, mean %llu (black %u); %u words with bits above "
	    "[9:0]; cell means %llu %llu / %llu %llu; middle line: %04x %04x %04x %04x %04x %04x %04x %04x\n", cur->name, frame_no,
	    lo, hi, sum / 4096, BLACK_LEVEL, high_bits, place[0] / 1024, place[1] / 1024, place[2] / 1024, place[3] / 1024,
	    mid[0], mid[1], mid[2], mid[3], mid[4], mid[5], mid[6], mid[7]);
}

/*
 * cam_s9_rear_probe=2: the rear camera powered up at the start exactly as its stream does it (rear_up()), its model ID
 * and revision read, and powered down again (rear_down()): the log says what answers before anybody opens the camera
 */
void
rear_boot_probe(void)
{
	if (rear_probe < 2) {
		return;
	}
	say("exynos_camera: rear: the start's probe: powered up as the stream would, the ID read, powered down\n");
	cur = &paths[REAR];
	if (rear_up()) {
		rear_down();
	} else {
		say("exynos_camera: rear: THE START'S PROBE FAILED (the lines above)\n");
	}
	cur = &paths[FRONT];
}

#endif /* HAKIOS_DEVICE_IS_STAR2LTE */
