#define HAKIOS_SOC_FIXED
/*
 * hakios.exynos_camera_sensor.c: the front sensor (S5K3H1) on its I2C: register reads and writes, the mode table, the
 * exposure and the auto-exposure (meter, step), the bus look and scan, the power-up and ID (sensor_up). One file of
 * the Galaxy S9's camera driver: hakios.exynos_camera.c says what the driver does, hakios.exynos_camera_internal.h
 * what each file owns.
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
bool hakios_s9rear_mode(void);

/* a register of the sensor: its 16-bit address written, a repeated start, len bytes read */
uint32_t
sensor_get(uint16_t reg, uint8_t *buf, uint32_t len)
{
	uint8_t address[2] = { (uint8_t)(reg >> 8), (uint8_t)reg };
	uint32_t error = hakios_hsi2c_message(sbus, sensor_addr, false, address, 2, false);

	return error ? error : hakios_hsi2c_message(sbus, sensor_addr, true, buf, len, true);
}

void
look_pins(const char *when)
{
	say("exynos_camera: %s: reset gpg2-5 CON %x DAT %u; MCLK1 gpc1-5 CON %x DAT %u; bus gpp5-2/3 CON %x %x\n", when,
	    (rd(peric0 + GPG2, 0) >> (4 * RESET_PIN)) & 0xf, (rd(peric0 + GPG2, 4) >> RESET_PIN) & 1,
	    (rd(peric1 + GPC1, 0) >> (4 * MCLK_PIN)) & 0xf, (rd(peric1 + GPC1, 4) >> MCLK_PIN) & 1,
	    (rd(peric1 + GPP5, 0) >> 8) & 0xf, (rd(peric1 + GPP5, 0) >> 12) & 0xf);
}

/* ---- the sensor's registers, written ---- */

bool sensor_broken;

bool
sensor_put(uint16_t reg, uint16_t value, uint32_t bytes)
{
	uint8_t buf[4] = { (uint8_t)(reg >> 8), (uint8_t)reg, 0, 0 };
	uint32_t error;

	if (bytes == 2) {
		buf[2] = (uint8_t)(value >> 8);
		buf[3] = (uint8_t)value;
	} else {
		buf[2] = (uint8_t)value;
	}
	error = hakios_hsi2c_message(sbus, sensor_addr, false, buf, 2 + bytes, true);
	if (error != 0) {
		say("exynos_camera: the sensor did not take %#06x = %#x (%x)\n", reg, value, error);
		sensor_broken = true;
		return false;
	}
	return true;
}

/*
 * Setfile A's 1632 x 1224 at 30 frames a second (fimc-is-cis-3h1-setA.h, sensor_3h1_setfile_A_1632x1224_30fps): the
 * sensor's own register values, as data. Every one is a 16-bit write.
 */
static const uint16_t mode_1632x1224[][2] = {
	{ 0xFCFC, 0x4000 }, { 0x6028, 0x2000 }, { 0x6214, 0x7971 }, { 0x6218, 0x7150 }, { 0x0344, 0x0010 },
	{ 0x0348, 0x0CCF }, { 0x0346, 0x0010 }, { 0x034A, 0x099F }, { 0x034C, 0x0660 }, { 0x034E, 0x04C8 },
	{ 0x0408, 0x0000 }, { 0x040A, 0x0000 }, { 0x0342, 0x2970 }, { 0x0340, 0x04F2 }, { 0x0900, 0x0112 },
	{ 0x0386, 0x0003 }, { 0x0400, 0x0001 }, { 0x0404, 0x0020 }, { 0x379E, 0x0104 }, { 0x31B8, 0x0020 },
	{ 0x37FA, 0x0032 }, { 0xF46C, 0x0010 }, { 0xF414, 0x64C6 }, { 0xF416, 0x002F }, { 0xF462, 0x0000 },
	{ 0xF464, 0x0000 }, { 0xF476, 0x0082 }, { 0x37C2, 0x0804 }, { 0x37C6, 0x0403 }, { 0x37BE, 0x0909 },
	{ 0x37BA, 0x130D }, { 0xF44C, 0x0014 }, { 0xF452, 0x000B }, { 0xF44E, 0x0012 }, { 0x37DE, 0x0000 },
	{ 0x37E0, 0x7FE7 }, { 0x37E2, 0x03FF }, { 0x37F0, 0x007F }, { 0x0200, 0x13B8 }, { 0x021C, 0x13B8 },
	{ 0x3158, 0x0060 }, { 0x3254, 0x0001 }, { 0x3258, 0x0001 }, { 0x325C, 0x0003 }, { 0x3260, 0x0002 },
	{ 0x3298, 0x000A }, { 0x32B8, 0x0002 }, { 0x32BC, 0x0000 }, { 0x31B2, 0x0200 }, { 0x3ACE, 0xFECD },
	{ 0x3B00, 0xFEF6 }, { 0x3B32, 0xFEF6 }, { 0x3E0C, 0x0FF7 }, { 0x3DF8, 0x1008 }, { 0x3E02, 0x1008 },
	{ 0x3AC4, 0xFF29 }, { 0x3AF6, 0xFF3E }, { 0x3B28, 0xFF3E }, { 0x3E0A, 0x0FF7 }, { 0x3DF6, 0x1000 },
	{ 0x3E00, 0x1000 }, { 0x3ABA, 0xFF43 }, { 0x3AEC, 0xFF7B }, { 0x3B1E, 0xFF7B }, { 0x3E08, 0x1000 },
	{ 0x3DF4, 0x0FF7 }, { 0x3DFE, 0x0FF7 }, { 0x3DE4, 0x0001 }, { 0x3AA4, 0x0100 }, { 0xF4A2, 0x000C },
	{ 0x0136, 0x1A00 }, { 0x1130, 0x43CA }, { 0x1132, 0x0000 }, { 0x0304, 0x0007 }, { 0x0306, 0x00A3 },
	{ 0x030C, 0x0003 }, { 0x030E, 0x0053 }, { 0x300A, 0x0001 }, { 0x3092, 0x0000 }, { 0x31AA, 0x0001 },
	{ 0xB134, 0x0000 }, { 0x307C, 0x0340 }, { 0x3052, 0x0104 }, { 0x6214, 0x7970 }, { 0x0216, 0x0000 },
};
#define MODE_ENTRIES    (sizeof(mode_1632x1224) / sizeof(mode_1632x1224[0]))

/* ---- step 5: a frame of the sensor's ---- */

static uint32_t
sensor_get16(uint16_t reg)
{
	uint8_t b[2] = { 0, 0 };

	return sensor_get(reg, b, 2) ? 0xffffffffu : (uint32_t)((b[0] << 8) | b[1]);
}
#define AE_CLIP                 1000            /* a sample at or above this is clipped */

uint32_t ae_lines, ae_again = 0x20, ae_dgain = 0x100;   /* as last written */
uint32_t again_min = 0x20, again_max = 0x200, dgain_max = 0x400;
uint32_t cam_ae = 1, cam_ae_frames = 15, cam_dgain = 0x400;
uint32_t dma_errors, slot_fix, ring_written, ring_checks;     /* frame_wait()'s */

uint32_t cam_bayer = 1, cam_stride;
const uint8_t bayer_place[4][4] = {      /* the colour of a cell's four places (0 R, 1 G, 2 B), row by row */
	{ 0, 1, 1, 2 }, { 1, 0, 2, 1 }, { 1, 2, 0, 1 }, { 2, 1, 1, 0 },
};

void
meter(vm_offset_t raw, struct meter *m)
{
	const uint8_t *place = bayer_place[cam_bayer & 3];
	uint64_t sum[3] = { 0, 0, 0 };
	uint32_t n = 0, clip = 0;

	for (uint32_t y = FRAME_H / 4; y < FRAME_H * 3 / 4; y += 16) {
		const volatile uint32_t *top = (const volatile uint32_t *)(raw + (uint64_t)y * LINE_BYTES);
		const volatile uint32_t *bottom = (const volatile uint32_t *)(raw + (uint64_t)(y + 1) * LINE_BYTES);

		for (uint32_t x = FRAME_W / 4; x < FRAME_W * 3 / 4; x += 16) {
			uint32_t a = top[x / 2], b = bottom[x / 2];
			uint32_t v[4] = { a & 0x3ff, (a >> 16) & 0x3ff, b & 0x3ff, (b >> 16) & 0x3ff };

			for (uint32_t i = 0; i < 4; i++) {
				sum[place[i]] += v[i] > BLACK_LEVEL ? v[i] - BLACK_LEVEL : 0;
				clip += place[i] == 1 && v[i] >= AE_CLIP;
			}
			n++;
		}
	}
	m->cells = n;
	m->mean[0] = (uint32_t)(sum[0] / n);
	m->mean[1] = (uint32_t)(sum[1] / (2 * n));
	m->mean[2] = (uint32_t)(sum[2] / n);
	m->clipped = clip * 1000 / (2 * n);
}

bool
exposure_put(uint32_t lines, uint32_t again, uint32_t dgain)
{
	bool ok;

	ok = (!sensor_hold || sensor_put(0x0104, 0x01, 1)) && sensor_put(0x0202, (uint16_t)lines, 2) &&
	    sensor_put(0x0204, (uint16_t)again, 2) && sensor_put(0x020E, (uint16_t)dgain, 2);
	if (sensor_hold) {
		(void)sensor_put(0x0104, 0x00, 1);
	}
	if (ok) {
		ae_lines = lines;
		ae_again = again;
		ae_dgain = dgain;
	}
	return ok;
}

/* the exposure in 1/256 of a line at 1x: lines x analog x digital */
static uint64_t
exposure_now(void)
{
	return (uint64_t)ae_lines * ae_again * ae_dgain / 32;
}

/* one step of the meter's: true when the green is near the aim (or the exposure can go no further that way) */
bool
ae_step(const struct meter *m, bool half)
{
	const struct cam_exposure_range range = { MODE_LINES - MODE_MARGIN, again_min, again_max, dgain_max };
	uint64_t now = exposure_now(), want;
	uint32_t l, a, d;

	if (cam_ae_want(now, m->mean[1], m->clipped, AE_AIM, half, &want)) {
		return true;
	}
	cam_exposure_split(want, &range, &l, &a, &d);
	if (l == ae_lines && a == ae_again && d == ae_dgain) {
		return true;                            /* at an end of the range */
	}
	(void)exposure_put(l, a, d);
	return false;
}

/* the gains' range as the sensor gives it (0x0084, 0x0086, 0x1086), sanity-checked */
static void
gains_read(void)
{
	uint32_t lo = sensor_get16(0x0084), hi = sensor_get16(0x0086), dhi = sensor_get16(0x1086);

	again_min = lo >= 0x20 && lo <= 0x40 ? lo : 0x20;
	again_max = hi > again_min && hi <= 0x400 ? hi : 0x200;
	dgain_max = dhi >= 0x100 && dhi <= 0x1000 ? dhi : 0x400;
	dgain_max = dgain_max > cam_dgain ? cam_dgain : dgain_max;
	say("exynos_camera: 5: the gains: analog %#x to %#x (0x0084, 0x0086: %#x, %#x), digital to %#x (0x1086: %#x, "
	    "capped at cam_s9_dgain %#x)\n", again_min, again_max, lo, hi, dgain_max, dhi, cam_dgain);
}

/* the mode's table, then the exposure; false if the sensor did not take them */
bool
mode_load(void)
{
	uint32_t exp = cam_exp;

	exp = exp < 2 ? 2 : exp;
	exp = exp > MODE_LINES - MODE_MARGIN ? MODE_LINES - MODE_MARGIN : exp;
	if (cam_rear) {
		/* the S5K2L3's tables (hakios.exynos_camera_rear.c), then the exposure as the front's: the same registers */
		if (!hakios_s9rear_mode()) {
			sensor_broken = true;
			return false;
		}
		gains_read();
		if (!exposure_put(exp, cam_gain, 0x100)) {
			return false;
		}
		say("exynos_camera: 5: read back: output %u x %u, frame %u lines of %u clocks, exposure %u, gain %#x, digital %#x "
		    "(a line here is %u ns)\n", sensor_get16(0x034C), sensor_get16(0x034E), sensor_get16(0x0340),
		    sensor_get16(0x0342), sensor_get16(0x0202), sensor_get16(0x0204), sensor_get16(0x020E), line_ns);
		return true;
	}
	say("exynos_camera: 5: the sensor's mode: setfile A's 1632 x 1224 at 30 frames a second, %u 16-bit writes; then "
	    "0x3092 = 0, exposure %u lines (0x0202), analog gain %#x (0x0204, 0x20 is 1x), digital 1x; auto-exposure %s\n",
	    (unsigned)MODE_ENTRIES, exp, cam_gain, cam_ae ? "on" : "off (cam_s9_ae=0)");
	delay_for_interval(3, NSEC_PER_MSEC);
	for (uint32_t i = 0; i < MODE_ENTRIES; i++) {
		if (!sensor_put(mode_1632x1224[i][0], mode_1632x1224[i][1], 2)) {
			return false;
		}
	}
	if (!sensor_put(0x3092, 0x0000, 2) || !sensor_put(0x6028, 0x2000, 2)) {
		return false;
	}
	gains_read();
	if (!exposure_put(exp, cam_gain, 0x100)) {
		return false;
	}
	say("exynos_camera: 5: read back: output %u x %u, frame %u lines of %u clocks, exposure %u, gain %#x, digital %#x\n",
	    sensor_get16(0x034C), sensor_get16(0x034E), sensor_get16(0x0340), sensor_get16(0x0342), sensor_get16(0x0202),
	    sensor_get16(0x0204), sensor_get16(0x020E));
	return true;
}

/* the sensor's bus as it stands: the HSI2C's registers, its USI and CMU_PERIC1 clocks, the pins, CIS_CLK1 */
static void
bus_look(const char *step)
{
	vm_offset_t r = sensor_bus.regs, c = sensor_bus.cmu;

	say("exynos_camera: %s: the sensor's HSI2C (0x108F0000): CTL %x FIFO_CTL %x INT_EN %x INT_STAT %x FIFO_STAT %x CONF %x "
	    "TIMEOUT %x TRANS_STATUS %x TIMING_FS1 %x FS2 %x FS3 %x USI_CON %x USI_OPT %x; %llu transfers, %llu errors, the "
	    "last %x (INT_STAT: 0x100 abort, 0x200 no ack, 0x400 no device, 0x800 time-out)\n", step, rd(r, 0x00),
	    rd(r, 0x04), rd(r, 0x20), rd(r, 0x24), rd(r, 0x30), rd(r, 0x40), rd(r, 0x48), rd(r, 0x50), rd(r, 0x60),
	    rd(r, 0x64), rd(r, 0x68), rd(r, 0xC4), rd(r, 0xC8), sensor_bus.transfers, sensor_bus.errors,
	    sensor_bus.last_error);
	say("exynos_camera: %s: its USI mode word (0x1081102C) %x (4: I2C); CMU_PERIC1: mux %x, divider %x, gates %x %x %x %x "
	    "(bit 21 on, 20 manual), Q-channel %x\n", step, *(volatile uint32_t *)sensor_bus.usi, rd(c, sensor_bus.mux),
	    rd(c, sensor_bus.div), rd(c, sensor_bus.gates[0]), rd(c, sensor_bus.gates[1]), rd(c, sensor_bus.gates[2]),
	    rd(c, sensor_bus.gates[3]), rd(c, sensor_bus.qch));
	say("exynos_camera: %s: pins (CON DAT PUD DRV): gpp5 (the bus, pins 2 and 3) %x %x %x %x; gpc1 (MCLK1, pin 5) %x %x %x "
	    "%x; gpg2 (the reset, pin 5) %x %x %x %x\n", step, rd(peric1 + GPP5, 0), rd(peric1 + GPP5, 4),
	    rd(peric1 + GPP5, 8), rd(peric1 + GPP5, 0xC), rd(peric1 + GPC1, 0), rd(peric1 + GPC1, 4), rd(peric1 + GPC1, 8),
	    rd(peric1 + GPC1, 0xC), rd(peric0 + GPG2, 0), rd(peric0 + GPG2, 4), rd(peric0 + GPG2, 8), rd(peric0 + GPG2, 0xC));
	say("exynos_camera: %s: CIS_CLK1 (CMU_TOP): mux %x (bit 0: 0 OSCCLK), divider %x ([4:0] + 1), gate %x (bit 21 on, 20 "
	    "manual), Q-channel %x: MCLK %s\n", step, rd(cmu_top, CIS1_MUX), rd(cmu_top, CIS1_DIV), rd(cmu_top, CIS1_GATE),
	    rd(cmu_top, CIS1_QCH), ((rd(cmu_top, CIS1_MUX) & 1) == 0 && (rd(cmu_top, CIS1_DIV) & 0x1f) == 0 &&
	    (rd(cmu_top, CIS1_GATE) & (GATE_MANUAL | GATE_ON)) == (GATE_MANUAL | GATE_ON)) ? "26 MHz, gated on" :
	    "NOT 26 MHz and on");
}

/*
 * The bus scanned, reads only: a one-byte read at each 7-bit address, the ones that acknowledge listed. Then only the
 * other addresses a 3H1 may sit at are asked for the model ID (two address bytes written, two read: never at 0x50-0x57,
 * where an EEPROM would take the second byte as data). true: the sensor found, sensor_addr set.
 */
static const uint8_t sensor_alternatives[] = { 0x10, 0x1A, 0x20, 0x2D, 0x36, 0x5A };

static bool
bus_scan(void)
{
	char list[3 * 112 + 1];
	uint8_t seen[0x78] = { 0 }, b, model[2];
	uint32_t n = 0, len = 0;

	for (uint8_t a = 0x08; a <= 0x77; a++) {
		if (hakios_hsi2c_message(&sensor_bus, a, true, &b, 1, true) == 0) {
			seen[a] = 1;
			n++;
			len += (uint32_t)snprintf(list + len, sizeof(list) - len, " %02x", a);
		}
	}
	say("exynos_camera: 2: the bus scanned (a one-byte read at 0x08-0x77, nothing written): %u address(es) answer%s\n",
	    n, n ? list : ": none (no device on the bus is powered, or the bus itself is wrong: the registers above)");
	for (uint32_t i = 0; i < sizeof(sensor_alternatives); i++) {
		uint8_t a = sensor_alternatives[i];

		if (!seen[a]) {
			continue;
		}
		sensor_addr = a;
		model[0] = model[1] = 0;
		if (sensor_get(0x0000, model, 2) == 0 && ((model[0] << 8) | model[1]) != 0 &&
		    ((model[0] << 8) | model[1]) != 0xffff) {
			say("exynos_camera: 2: at %#x: model ID %#06x: THE SENSOR IS AT %#x (not the device tree's 0x35); used for the "
			    "run\n", a, (model[0] << 8) | model[1], a);
			return true;
		}
		say("exynos_camera: 2: at %#x: no model ID (%02x %02x)\n", a, model[0], model[1]);
	}
	sensor_addr = sensor_addr_given;
	return false;
}

/* step 2: the front camera's power-up in Android's order, and its ID read; false (and powered down) if it does not answer */
bool
sensor_up(void)
{
	uint8_t model[2] = { 0 }, revision = 0, frames = 0, mode = 0;
	uint32_t error;

	if (cam_rear) {
		return rear_sensor_up();
	}
	for (uint32_t i = 0; i < NLDOS; i++) {
		if (ldos[i].switched && (found[i] & LDO_ON) && (found[i] & LDO_VSEL) != ldos[i].vsel) {
			say("exynos_camera: 2: %s is on at another voltage: someone else has it; nothing is written\n", ldos[i].name);
			return false;
		}
	}
	if ((b2ctrl1_found & BUCK_ON) != 0 && ((b2ctrl1_found & BUCK_ON) != BUCK_ON || b2ctrl2_found != BUCK2_VSEL)) {
		say("exynos_camera: 2: BUCK2 is on in another mode or at another voltage (%#x, %#x): someone else has it; "
		    "nothing is written\n", b2ctrl1_found, b2ctrl2_found);
		return false;
	}
	say("exynos_camera: 2: the front camera's power-up (Android's order for star: BUCK2, VDDAF, VDDA, VDDIO, VDDD)\n");
	powered = true;
	clock_on();
	(void)hakios_exynos_gpio_out(GPIO_PERIC0_PA + GPG2, RESET_PIN, false);
	if (!buck2_on()) {
		power_down();
		return false;
	}
	spin_us(200);
	if (!ldo_on(VDDAF) || !ldo_on(VDDA) || !ldo_on(VDDIO) || !ldo_on(VDDD)) {
		power_down();
		return false;
	}
	spin_us(1000);
	hakios_hsi2c_power(&sensor_bus);        /* "on_i2c": the pins to function 3 (and the bus's clocks) */
	hakios_hsi2c_reset(&sensor_bus);
	spin_us(10);
	(void)hakios_exynos_gpio_out(GPIO_PERIC0_PA + GPG2, RESET_PIN, true);
	(void)hakios_exynos_gpio_function(GPIO_PERIC1_PA + GPC1, MCLK_PIN, 2);
	delay_for_interval(9, NSEC_PER_MSEC);
	look_pins("2");

	error = sensor_get(0x0000, model, 2);
	if (error != 0) {
		say("exynos_camera: 2: the sensor does not answer at %#x (%x): 20 ms more, and again\n", sensor_addr, error);
		delay_for_interval(20, NSEC_PER_MSEC);
		error = sensor_get(0x0000, model, 2);
	}
	if (error != 0) {
		say("exynos_camera: 2: the sensor does not answer at %#x (%x)\n", sensor_addr, error);
		bus_look("2");
		if (!bus_scan()) {
			power_down();
			return false;
		}
		error = sensor_get(0x0000, model, 2);
		if (error != 0) {
			power_down();
			return false;
		}
	}
	(void)sensor_get(0x0002, &revision, 1);
	(void)sensor_get(0x0005, &frames, 1);
	(void)sensor_get(0x0100, &mode, 1);
	say("exynos_camera: 2: THE SENSOR ANSWERS: model ID %#06x, revision %#x, frame count %u, mode_select %#x "
	    "(0: standby)\n", (model[0] << 8) | model[1], revision, frames, mode);
	if (cam_af) {
		hakios_ak737x_up();     /* VDDAF came up with the sensor's supplies: the lens's chip and the EEPROM */
	}
	return true;
}

#endif /* HAKIOS_DEVICE_IS_STAR2LTE */
