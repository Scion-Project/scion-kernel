/*
 * hakios.exynos_camera_rear_lens.c: the rear lens's stabiliser (the OIS MCU) and two-stop iris on their bus,
 * kern.hakios.ois and kern.hakios.aperture, and the entry points hakios_s9rear_lens_bus, _lens_up, _lens_down, _poll.
 * One file of the Galaxy S9's rear camera driver: hakios.exynos_camera_rear.c says what it does,
 * hakios.exynos_camera_rear_internal.h what each file owns.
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
#ifndef HAKIOS_DEVICE_IS_STAR2LTE

#include "hakios.exynos_camera_rear_internal.h"

/*
 * ---- the lens's bus: the lens's motor, the OIS controller and the aperture's driver ----
 *
 * hsi2c@10870000, "I2C_CAM1" of PERIC1 (hsi2c1), 400 kHz; pins gpc0-2 (SCL) and gpc0-3 (SDA), function 2 with their
 * pull-ups while the camera is up ("hsi2c1-bus"), inputs without a pull when it is down; in CMU_PERIC1:
 * GATE_CLK_PERIC1_I2C_CAM1 0x2024, its reset synchroniser's clock 0x2008, IPCLK 0x2068, PCLK 0x206C,
 * QCH_CON_I2C_CAM1_QCH 0x300C, DIV_CLK_PERIC1_I2C_CAM1 0x1804. Three chips: the lens's motor at 0x0C (an AK737x:
 * hakios.ak737x.c, which is given this bus, cam_af=N), the OIS controller at 0x24 and the aperture's driver at 0x4C.
 * All of it is used from the camera's thread only (one driver per bus).
 *
 * THE OIS (cam_rear_ois=N). A Rumba S4 controller with its own flash (firmware, gyro and hall calibration) and gyro.
 * 16-bit register addresses, one byte each: 0x0000 the servo (1 on, 0 off), 0x0001 the status (0x01 idle, 0x13 too
 * after a mode change; anything else: busy or a fault), 0x0002 the mode (0 still, 1 video, 5 centring: the lens held in
 * the middle), 0x0004-0x0005 the error word, 0x0006 a second status, 0x0030 = 3 the gyro's sleep (written after the
 * servo is switched off), 0x0238 and 0x023A the gyro gain's fade up and down in ms (16 bits, low byte first: 1000 each
 * before the first mode), 0x00F8-0x00FB and 0x007C-0x007F the firmware's version text, 0x03F0 the clock it expects on
 * its pin (32 bits, low byte first: 26 MHz, 0x018CBA80, is this board's), 0x021A and 0x021C the hall centre, 0x0248 and
 * 0x024A the gyro's two axes as the offset test reads them (16 bits, low byte first). Its supplies are switched with
 * the sensor's from cam_rear_ois=1 on, in Android's order; its reset is the sensor's.
 *   1  a look: the status waited for (300 ms at the most), the version, error, mode, clock and centre read. Nothing is
 *      written to it.
 *   2  that, and the servo: the two fades, the mode (cam_rear_ois_mode: 0 still, 1 video, 5 centring), 0x0000 = 1, as
 *      fimc_is_set_ois_mode_s4 does; only if the look found it idle, without an error and on a 26 MHz clock. Before the
 *      supplies go: 0x0000 = 0, idle waited for, 0x0030 = 3 (fimc_is_ois_gyro_sleep_s4).
 * NEVER WRITTEN, whoever asks: 0x0003 (it stores the registers in the flash), 0x000D and 0x000E (reset and flash
 * commands), 0x000F-0x0011, 0x0012-0x0014 (the self tests and the gyro calibration, which store their results), 0x03F0-
 * 0x03F5 (the clock, which Android rewrites and stores when it differs: here a controller on another clock is reported
 * and left alone), and anything of the firmware update. ois_put() takes 0x0000, 0x0002, 0x0030 and the four fade bytes,
 * with the values above, and nothing else. kern.hakios.ois.mode (0, 1, 5; 255: servo off) changes the mode in a
 * stream; kern.hakios.ois.dump=1 prints the state, the gyro and the centre once, =N (2 and up) every Nth frame, =-1 once
 * with the registers 0x0000-0x025F as hex (read only): two of those, compared, show which bytes are alive.
 *
 * THE APERTURE (cam_rear_ap=N). An AK7372 used as the driver of a two-stop iris, F1.5 and F2.4, which stays where it was
 * put without power. 8-bit registers: 0x00 and 0x01 a 10-bit position ([9:2], then [1:0] in bits 7-6), 0x02 the mode
 * (0 active), 0xA6 the drive (0x7B: open loop, 0: back), 0xAE the chip's write protection. Android's driver
 * (fimc-is-aperture-ak7372.c), as it runs at every opening of the camera:
 *   init   0xAE = 0x3B ("setting mode"), the position 511, the mode 0
 *   move   0xA6 = 0x7B, the position 0 (F1.5) or 1023 (F2.4), 10 ms; 0xA6 = 0, the position 511, 15 ms
 *   close  if the iris is not at F1.5: (the OIS to centring, 10 ms,) 0xA6 = 0x7B, the position 0, 10 ms; then the supplies
 *          go: F1.5 is where the iris rests
 * 0xAE = 0x3B releases the chip's write protection for the run: without it the chip acknowledges 0xA6 and keeps
 * nothing of it, and the iris does not move (the phone, 12 November: the same brightness before and after). It stores
 * nothing by itself. What would store is a command written to register 0x03, which makes the chip copy its settings
 * (0x10-0x25) into its own permanent memory: Android's aperture driver never writes it, and neither does this file,
 * ever, nor 0x10-0x25. ap_put() is the only way to the chip and takes 0xAE = 0x3B, 0xA6 = 0x7B or 0, 0x00, 0x01 and
 * 0x02 = 0; anything else is refused and said. (The lens's motor at 0x0C is another chip of the same family with its
 * own driver, hakios.ak737x.c: its 0xAE is never written.)
 *   1  a look: registers 0x00-0x03 and 0xA6 read. Nothing written: the iris stays where it rests.
 *   15 or 24: the look, and the iris put at F1.5 or F2.4 at each power-up of the camera.
 * kern.hakios.aperture.go=15 or 24 (with cam_rear_ap not 0) moves it in a stream. An iris this driver has moved is put
 * back at F1.5, Android's close, before the supplies go, and the log says so.
 */
struct hakios_hsi2c lens_bus = {
	.name = "cam-rear-lens",
	.regs_pa = 0x10870000UL,                        /* hsi2c@10870000: I2C_CAM1 of PERIC1 (hsi2c1) */
	.usi_mode_pa = 0,
	.cmu_pa = EXYNOS_CMU_PERIC1_PA, .cmu_size = 0x4000,
	.gates = { 0x2024, 0x2008, 0x2068, 0x206C }, .ngates = 4,
	.qch = 0x300C, .div = 0x1804, .mux = 0x0120,
	.pins_pa = EXYNOS_GPIO_PERIC1_PA + 0x60,        /* gpc0: SCL pin 2, SDA pin 3, function 2 */
	.pins_mask = 0xff00u, .pins_want = 0x2200u,
	.ipclk_mhz = 400, .bus_hz = 400000,
};
static bool lens_mapped, lens_up;

#define OIS                     0x24
#define OIS_CTRL                0x0000
#define OIS_STATUS              0x0001
#define OIS_MODE                0x0002
#define OIS_GYRO_SLEEP          0x0030
#define OIS_FADE_UP             0x0238
#define OIS_FADE_DOWN           0x023A
#define OIS_CLOCK               0x03F0
#define OIS_CLOCK_26MHZ         0x018CBA80u
#define OIS_IDLE(s)             ((s) == 0x01 || (s) == 0x13)
#define AP                      0x4C

static bool ois_answers, ois_ok, ois_on, ois_said, ap_answers, ap_said, ap_ready;
static int ois_status = -1, ois_mode_now = -1, ois_mode_ask = -1, ois_dump, ois_error = -1;
static int ap_at, ap_go;                /* 15 or 24 once put there by this driver (0: where it rests) */
SYSCTL_DECL(_kern_hakios);
SYSCTL_NODE(_kern_hakios, OID_AUTO, ois, CTLFLAG_RW | CTLFLAG_LOCKED, 0, "the Galaxy S9's rear camera's stabiliser (hakios.exynos_camera_rear.c, cam_rear_ois=N)");
SYSCTL_INT(_kern_hakios_ois, OID_AUTO, status, CTLFLAG_RD | CTLFLAG_KERN | CTLFLAG_LOCKED, &ois_status, 0, "the controller's status register (0x0001) as last read: 1 idle, 2 the servo running; -1: not read");
SYSCTL_INT(_kern_hakios_ois, OID_AUTO, error, CTLFLAG_RD | CTLFLAG_KERN | CTLFLAG_LOCKED, &ois_error, 0, "its error word (0x0004-0x0005) as last read; -1: not read");
SYSCTL_INT(_kern_hakios_ois, OID_AUTO, mode_now, CTLFLAG_RD | CTLFLAG_KERN | CTLFLAG_LOCKED, &ois_mode_now, 0, "the mode the servo was last switched on in (0 still, 1 video, 5 centring); -1: off");
SYSCTL_INT(_kern_hakios_ois, OID_AUTO, mode, CTLFLAG_RW | CTLFLAG_KERN | CTLFLAG_LOCKED, &ois_mode_ask, 0, "set in a run with cam_rear_ois=2: 0 still, 1 video, 5 centring, 255 the servo off; taken at the stream's next frame");
SYSCTL_INT(_kern_hakios_ois, OID_AUTO, dump, CTLFLAG_RW | CTLFLAG_KERN | CTLFLAG_LOCKED, &ois_dump, 0, "set: 1 the state, gyro and centre once; N (2 and up) every Nth frame of the stream; -1 once with registers 0x0000-0x025F as hex");
SYSCTL_NODE(_kern_hakios, OID_AUTO, aperture, CTLFLAG_RW | CTLFLAG_LOCKED, 0, "the Galaxy S9's rear camera's iris (hakios.exynos_camera_rear.c, cam_rear_ap=N)");
SYSCTL_INT(_kern_hakios_aperture, OID_AUTO, at, CTLFLAG_RD | CTLFLAG_KERN | CTLFLAG_LOCKED, &ap_at, 0, "15 (F1.5) or 24 (F2.4) once this driver put it there; 0: where it rested");
SYSCTL_INT(_kern_hakios_aperture, OID_AUTO, go, CTLFLAG_RW | CTLFLAG_KERN | CTLFLAG_LOCKED, &ap_go, 0, "set to 15 or 24 in a run with cam_rear_ap: the iris to F1.5 or F2.4 at the stream's next frame");

struct hakios_hsi2c *
hakios_s9rear_lens_bus(void)
{
	return &lens_bus;
}

static uint32_t
ois_get(uint16_t reg, uint8_t *buf, uint32_t len)
{
	uint8_t address[2] = { (uint8_t)(reg >> 8), (uint8_t)reg };
	uint32_t error = hakios_hsi2c_message(&lens_bus, OIS, false, address, 2, false);

	return error ? error : hakios_hsi2c_message(&lens_bus, OIS, true, buf, len, true);
}

static uint32_t
ois_get16(uint16_t reg)
{
	uint8_t b[2] = { 0, 0 };

	return ois_get(reg, b, 2) ? 0xffffffffu : (uint32_t)(b[0] | (b[1] << 8));
}

/* The only way anything reaches the OIS controller: the servo, the mode, the gyro's sleep, the fades. */
static bool
ois_put(uint16_t reg, const uint8_t *value, uint32_t len)
{
	uint8_t buf[4] = { (uint8_t)(reg >> 8), (uint8_t)reg, value[0], len > 1 ? value[1] : 0 };
	bool allowed = false;

	switch (reg) {
	case OIS_CTRL:
		allowed = len == 1 && value[0] <= 1;
		break;
	case OIS_MODE:
		allowed = len == 1 && (value[0] == 0x00 || value[0] == 0x01 || value[0] == 0x05);
		break;
	case OIS_GYRO_SLEEP:
		allowed = len == 1 && value[0] == 0x03;
		break;
	case OIS_FADE_UP:
	case OIS_FADE_DOWN:
		allowed = len == 2;
		break;
	default:
		break;
	}
	if (!allowed || !ois_answers || cam_rear_ois < 2) {
		say("exynos_camera: rear: OIS %#06x = %#x refused: not a register and value this driver writes\n", reg, value[0]);
		return false;
	}
	if (hakios_hsi2c_message(&lens_bus, OIS, false, buf, 2 + len, true) != 0) {
		say("exynos_camera: rear: the OIS did not take %#06x = %#x (%#x)\n", reg, value[0], lens_bus.last_error);
		return false;
	}
	return true;
}

static bool
ois_put8(uint16_t reg, uint8_t value)
{
	return ois_put(reg, &value, 1);
}

static uint8_t
ois_wait_idle(uint32_t ms)
{
	uint8_t status = 0xff;

	for (uint32_t waited = 0; waited <= ms; waited += 5) {
		if (ois_get(OIS_STATUS, &status, 1) == 0 && OIS_IDLE(status)) {
			break;
		}
		spin_us(5000);
	}
	ois_status = status;
	return status;
}

static void
ois_state(const char *when)
{
	uint8_t status = 0xff, mode = 0xff, ctrl = 0xff, e[2] = { 0xff, 0xff }, s6 = 0xff;
	uint32_t gx, gy;

	(void)ois_get(OIS_CTRL, &ctrl, 1);
	(void)ois_get(OIS_STATUS, &status, 1);
	(void)ois_get(OIS_MODE, &mode, 1);
	(void)ois_get(0x0004, e, 2);
	(void)ois_get(0x0006, &s6, 1);
	gx = ois_get16(0x0248);
	gy = ois_get16(0x024A);
	ois_status = status;
	ois_error = e[0] | (e[1] << 8);
	say("exynos_camera: rear: OIS %s: servo (0x0000) %#x, status (0x0001) %#x, mode (0x0002) %#x, error (0x0004) %#x, 0x0006 "
	    "%#x; gyro (0x0248, 0x024A) %d %d; centre (0x021A, 0x021C) %d %d\n", when, ctrl, status, mode, ois_error, s6,
	    (int)(int16_t)gx, (int)(int16_t)gy, (int)(int16_t)ois_get16(0x021A), (int)(int16_t)ois_get16(0x021C));
}

/* registers 0x0000-0x025F and 0x03F0-0x03FF as hex, sixteen a line (reads only) */
static void
ois_hex(void)
{
	for (uint32_t reg = 0; reg < 0x0400; reg += 16) {
		uint8_t b[16];
		char hex[16 * 3 + 1];

		if (reg >= 0x0260 && reg < 0x03F0) {
			continue;
		}
		if (ois_get((uint16_t)reg, b, 8) != 0 || ois_get((uint16_t)(reg + 8), b + 8, 8) != 0) {
			say("exynos_camera: rear: OIS %#06x: not read (%#x)\n", reg, lens_bus.last_error);
			continue;
		}
		for (uint32_t k = 0; k < 16; k++) {
			snprintf(hex + 3 * k, 4, "%02x ", b[k]);
		}
		say("exynos_camera: rear: OIS %#06x: %s\n", reg, hex);
	}
}

/* the servo on in a mode, as fimc_is_set_ois_mode_s4 does; only a controller the look found well */
static void
ois_servo(uint32_t mode)
{
	static const uint8_t fade[2] = { 1000 & 0xff, 1000 >> 8 };
	static bool faded;

	if (!ois_ok || cam_rear_ois < 2) {
		return;
	}
	if (mode == 255) {
		if (ois_on) {
			(void)ois_put8(OIS_CTRL, 0);
			(void)ois_wait_idle(100);
			ois_on = false;
			ois_mode_now = -1;
			ois_state("after the servo was switched off");
		}
		return;
	}
	if (mode != 0 && mode != 1 && mode != 5) {
		return;
	}
	if (!faded) {
		(void)ois_wait_idle(100);
		faded = ois_put(OIS_FADE_UP, fade, 2) && ois_put(OIS_FADE_DOWN, fade, 2);
	}
	if (!ois_put8(OIS_MODE, (uint8_t)mode) || !ois_put8(OIS_CTRL, 1)) {
		return;
	}
	ois_on = true;
	ois_mode_now = (int)mode;
	spin_us(20000);
	say("exynos_camera: rear: OIS: the servo switched on in mode %u (%s): 0x0002 = %#x, 0x0000 = 1\n", mode,
	    mode == 0 ? "still" : mode == 1 ? "video" : "centring", mode);
	ois_state("20 ms after");
}

static void
ois_up(void)
{
	uint8_t v[8] = { 0 }, status;
	uint32_t clock;

	ois_on = false;
	ois_mode_now = -1;
	status = ois_wait_idle(300);
	if (status == 0xff && lens_bus.last_error != 0) {
		if (!ois_said) {
			say("exynos_camera: rear: OIS: nothing answers at %#x (%#x)\n", OIS, lens_bus.last_error);
		}
		ois_said = true;
		ois_answers = ois_ok = false;
		return;
	}
	ois_answers = true;
	(void)ois_get(0x00F8, v, 4);            /* 0x00F8, F9, (FA), FB */
	(void)ois_get(0x007C, v + 4, 4);
	clock = ois_get16(OIS_CLOCK) | (ois_get16(OIS_CLOCK + 2) << 16);
	ois_ok = OIS_IDLE(status) && clock == OIS_CLOCK_26MHZ;
	if (!ois_said || !ois_ok) {
		say("exynos_camera: rear: OIS: THE CONTROLLER ANSWERS at %#x: status %#x (%s), firmware version \"%c%c%c%c%c%c%c\" "
		    "(0x00FB, F9, F8, 0x007C-7F), 0x00FC-FD %#x, the clock it expects %u Hz (%s)\n", OIS, status,
		    OIS_IDLE(status) ? "idle" : "NOT idle: left alone", v[3], v[1], v[0], v[4], v[5], v[6], v[7], ois_get16(0x00FC),
		    clock, clock == OIS_CLOCK_26MHZ ? "26 MHz, this board's" : "NOT this board's 26 MHz: left alone, nothing written");
		ois_state("as found");
	}
	ois_said = true;
	if (cam_rear_ois >= 2 && ois_ok) {
		ois_servo(cam_rear_ois_mode);
	}
}

static uint32_t
ap_get(uint8_t reg, uint8_t *value)
{
	return hakios_hsi2c_read_reg(&lens_bus, AP, reg, value, 1);
}

/*
 * The only way anything reaches the aperture's chip: 0xAE = 0x3B (the write protection off for the run), the drive, the
 * position, the mode 0. Never 0x03 (the store command), never 0x10-0x25 (the stored settings), nothing else.
 */
static bool
ap_put(uint8_t reg, uint8_t value)
{
	uint8_t buf[2] = { reg, value };
	bool allowed = reg == 0x00 || (reg == 0x01 && (value & 0x3f) == 0) || (reg == 0x02 && value == 0x00) ||
	    (reg == 0xA6 && (value == 0x7B || value == 0x00)) || (reg == 0xAE && value == 0x3B);

	if (!allowed || !ap_answers || cam_rear_ap == 0) {
		say("exynos_camera: rear: aperture %#x = %#x refused: not a register and value this driver writes\n", reg, value);
		return false;
	}
	if (hakios_hsi2c_message(&lens_bus, AP, false, buf, 2, true) != 0) {
		say("exynos_camera: rear: the aperture's chip did not take %#x = %#x (%#x)\n", reg, value, lens_bus.last_error);
		return false;
	}
	return true;
}

static bool
ap_position(uint32_t pos)
{
	return ap_put(0x00, (uint8_t)(pos >> 2)) && ap_put(0x01, (uint8_t)((pos << 6) & 0xC0));
}

static void
ap_look(const char *when)
{
	uint8_t r[5] = { 0xff, 0xff, 0xff, 0xff, 0xff };

	if (ap_get(0x00, &r[0]) != 0) {
		say("exynos_camera: rear: aperture: nothing answers at %#x (%#x)\n", AP, lens_bus.last_error);
		ap_answers = false;
		return;
	}
	ap_answers = true;
	(void)ap_get(0x01, &r[1]);
	(void)ap_get(0x02, &r[2]);
	(void)ap_get(0x03, &r[3]);
	(void)ap_get(0xA6, &r[4]);
	say("exynos_camera: rear: aperture %s: THE CHIP ANSWERS at %#x: position registers %#x %#x (position %u of 1023), mode "
	    "%#x, product (0x03) %#x, drive (0xA6) %#x\n", when, AP, r[0], r[1], ((uint32_t)r[0] << 2) | (r[1] >> 6), r[2], r[3],
	    r[4]);
}

/* the iris to a stop: Android's move (back: its close, the first half only, before the supplies go) */
static void
ap_move(int stop, bool back)
{
	uint8_t drive = 0xff;

	if (!ap_answers || cam_rear_ap == 0 || (stop != 15 && stop != 24)) {
		return;
	}
	if (!ap_ready) {
		/* (sensor_ak7372_aperture_init: the write protection off, the position 511, the mode active) */
		if (!ap_put(0xAE, 0x3B) || !ap_position(511) || !ap_put(0x02, 0x00)) {
			return;
		}
		ap_ready = true;
	}
	if (!ap_put(0xA6, 0x7B)) {
		return;
	}
	(void)ap_get(0xA6, &drive);     /* (what the chip kept of it: without the unlock, nothing) */
	if (!ap_position(stop == 15 ? 0 : 1023)) {
		return;
	}
	spin_us(10000);
	if (!back) {
		if (!ap_put(0xA6, 0x00) || !ap_position(511)) {
			return;
		}
		spin_us(15000);
	}
	ap_at = stop;
	say("exynos_camera: rear: aperture: driven to F%s (0xA6 = 0x7B, which read back %#x; position %u, 10 ms%s)\n",
	    stop == 15 ? "1.5" : "2.4", drive, stop == 15 ? 0u : 1023u, back ? "; Android's close: THE IRIS IS LEFT AT F1.5" :
	    ", 0xA6 = 0, position 511, 15 ms");
	if (!back) {
		ap_look("after the move");
	}
}

/* after the sensor has answered: the bus, then the OIS and the aperture as the boot-args say */
void
hakios_s9rear_lens_up(void)
{
	if (!cam_rear || !powered) {
		return;
	}
	if (!lens_mapped) {
		say("exynos_camera: rear: the lens's bus: hsi2c@10870000 (I2C_CAM1 of PERIC1), pins gpc0-2 and gpc0-3\n");
		if (!hakios_hsi2c_map(&lens_bus, say)) {
			return;
		}
		lens_mapped = true;
	}
	hakios_hsi2c_power(&lens_bus);
	(void)hakios_exynos_gpio_pull(EXYNOS_GPIO_PERIC1_PA + GPC0, 2, 3);          /* (the device tree's hsi2c1-bus: the pins' pull-ups) */
	(void)hakios_exynos_gpio_pull(EXYNOS_GPIO_PERIC1_PA + GPC0, 3, 3);
	hakios_hsi2c_reset(&lens_bus);
	lens_up = true;
	ap_ready = false;
	if (cam_rear_ois >= 1) {
		ois_up();
	}
	if (cam_rear_ap != 0) {
		if (!ap_said) {
			ap_look("as found");
			ap_said = true;
		}
		if (cam_rear_ap == 15 || cam_rear_ap == 24) {
			ap_move((int)cam_rear_ap, false);
		}
	}
}

/* before the supplies go (also on the run's way out: nothing here sleeps) */
void
hakios_s9rear_lens_down(void)
{
	if (!lens_up) {
		return;
	}
	if (ap_ready && ap_answers) {
		/* sensor_ak7372_aperture_deinit: the OIS to centring (if its servo is on), 10 ms, then the iris to F1.5 */
		if (ois_on) {
			(void)ois_put8(OIS_MODE, 0x05);
			spin_us(10000);
		}
		ap_move(15, true);
	}
	if (ois_on) {
		(void)ois_put8(OIS_CTRL, 0);
		(void)ois_wait_idle(100);
		(void)ois_put8(OIS_GYRO_SLEEP, 0x03);
		spin_us(1000);
		ois_on = false;
		ois_mode_now = -1;
		say("exynos_camera: rear: OIS: the servo switched off (status %#x), the gyro put to sleep\n", ois_status);
	}
	(void)hakios_exynos_gpio_function(EXYNOS_GPIO_PERIC1_PA + GPC0, 2, 0);
	(void)hakios_exynos_gpio_function(EXYNOS_GPIO_PERIC1_PA + GPC0, 3, 0);
	(void)hakios_exynos_gpio_pull(EXYNOS_GPIO_PERIC1_PA + GPC0, 2, 0);
	(void)hakios_exynos_gpio_pull(EXYNOS_GPIO_PERIC1_PA + GPC0, 3, 0);
	lens_up = false;
}

/* each frame of a stream: what the sysctls asked for */
void
hakios_s9rear_poll(uint64_t frame)
{
	int go, mode, dump = ois_dump;

	if (!lens_up) {
		return;
	}
	go = __atomic_exchange_n(&ap_go, 0, __ATOMIC_ACQ_REL);
	if (go != 0 && cam_rear_ap != 0) {
		ap_move(go, false);
	}
	mode = __atomic_exchange_n(&ois_mode_ask, -1, __ATOMIC_ACQ_REL);
	if (mode >= 0) {
		ois_servo((uint32_t)mode);
	}
	if (dump != 0 && ois_answers) {
		if (dump == 1 || dump == -1) {
			ois_dump = 0;
		}
		if (dump == 1 || dump == -1 || (dump >= 2 && frame % (uint64_t)dump == 0)) {
			uint8_t b[16] = { 0 };

			ois_state("now");
			(void)ois_get(0x0070, b, 8);
			(void)ois_get(0x0080, b + 8, 8);
			say("exynos_camera: rear: OIS now: 0x0070-77: %02x %02x %02x %02x %02x %02x %02x %02x (0x0070, 16 bits, changed "
			    "between two looks with the phone still); 0x0080-87: %02x %02x %02x %02x %02x %02x %02x %02x\n", b[0], b[1],
			    b[2], b[3], b[4], b[5], b[6], b[7], b[8], b[9], b[10], b[11], b[12], b[13], b[14], b[15]);
		}
		if (dump == -1) {
			ois_hex();
		}
	}
}

#endif /* HAKIOS_DEVICE_IS_STAR2LTE */
