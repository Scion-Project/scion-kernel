#define HAKIOS_SOC_FIXED
/*
 * hakios.exynos_camera_star2_lens.c: the front lens's motor (af_*: the bus, its address, a position written, up and
 * down). One file of the Galaxy S9+'s camera driver (original port by Anan Jaser): hakios.exynos_camera_star2.c says
 * what the driver does, hakios.exynos_camera_star2_internal.h what each file owns.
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

/*
 * ---- the lens motors (focus) ----
 *
 * Both cameras' modules have an AKM AK737x at 0x0C (Apollo's star2 device tree: fimc-is-actuator@0C, "ak737x", on
 * hsi2c@10870000 -- the camera's own I2C1, gpc0-2/3 function 2 with pull-ups -- for the rear, id 0; on hsi2c@10900000 --
 * USI09 of PERIC1, gpp5-4/5 function 2, no pull, its USI selector 0x10811034 -- for the front, id 1). Their supplies
 * are the camera's (the rear's VDDAF_COMMON, the front's VDDAF_2.8V_VT), on while it is. fimc-is-actuator-ak737x.c:
 * a 9-bit position, register 0x00 = position >> 1, 0x01 = (position & 1) << 7; register 0x02 the mode, 0 active, 0x20
 * sleep; at start the first position (vendor_first_pos 120 of 511) and then active. User space asks positions of 0 to
 * 1023 (HAKIOS_CAMERA_FOCUS), taken here as 0 to 511. On the way down the lens is walked back towards its stop in
 * steps (thrown there it knocks) and the chip put to sleep. Not powered by this driver: the rear module's OIS, which
 * sits on the same bus (ois@24): if the rear's motor does not answer, that is the first thing to suspect.
 * Star2's telephoto has its own: fimc-is-actuator@0F ("ak737x", id 2, vendor_first_pos 0x78 as the others) on
 * hsi2c@10890000 -- I2C_CAM3, gpc0-6/7 function 2 with pull-ups ("hsi2c3-bus") --, nothing else on that bus, supplied
 * by VDDAF_2.8V_SUB with the tele (cmucal-sfr.c: gates 0x202C, 0x2010, 0x2078, 0x207C; Q-channel 0x3014; divider 0x180C).
 * cam_s9_af, read at init (hakios.exynos_camera_star2.c), says whether to focus.
 */
#define AK737X                  0x0C
#define AK737X_TELE             0x0F
#define AK737X_MODE             0x02
#define AK737X_ACTIVE           0x00
#define AK737X_SLEEP            0x20
#define AF_FIRST                240             /* vendor_first_pos 0x78 of 511, in user space's 0-1023 */
#define AF_PARK                 32
#define AF_PARK_STEP            48
/*
 * usi@10811034: USI09's mode word. The words go two to a USI from USI06's at 0x1081101C (USIn, then USIn_I2C):
 * 0x10811030 is USI08_I2C's (disabled in Apollo's tree); with it written instead, USI09 stayed unselected and its
 * HSI2C registers all read 0 (12 Nov: the front lens motor "does not answer", CTL 0 just after CTL_MASTER was written).
 */
#define FRONT_AF_USI_PA         0x10811034ULL
#define GPP5_AF_MASK            0x00ff0000u     /* gpp5-4 SCL, gpp5-5 SDA */
#define GPC0_AF_MASK            0x0000ff00u     /* gpc0-2 SCL, gpc0-3 SDA */
#define GPC0_TELE_AF_MASK       0xff000000u     /* gpc0-6 SCL, gpc0-7 SDA */

static struct hakios_hsi2c rear_af_bus = {
	.name = "cam-2l3-af", .regs_pa = 0x10870000,       /* I2C_CAM1 of PERIC1: no USI selector */
	.cmu_pa = EXYNOS_CMU_PERIC1_PA, .cmu_size = 0x4000,
	/* GATE_CLK_PERIC1_I2C_CAM1, its RSTNSYNC, IPCLK and PCLK; QCH_CON_I2C_CAM1; DIV_CLK_PERIC1_I2C_CAM1 */
	.gates = { 0x2024, 0x2008, 0x2068, 0x206c }, .ngates = 4,
	.qch = 0x300c, .div = 0x1804, .mux = 0x0120,
	.pins_pa = EXYNOS_GPIO_PERIC1_PA + GPC0, .pins_mask = GPC0_AF_MASK, .pins_want = 0x2200u,
	.ipclk_mhz = 400, .bus_hz = 400000,
};
static struct hakios_hsi2c front_af_bus = {
	.name = "cam-3h1-af", .regs_pa = 0x10900000, .usi_mode_pa = FRONT_AF_USI_PA,
	.cmu_pa = EXYNOS_CMU_PERIC1_PA, .cmu_size = 0x4000,
	/* GATE_CLK_PERIC1_USI09_USI, its RSTNSYNC, IPCLK and PCLK; QCH_CON_USI09_USI; DIV_CLK_PERIC1_USI09_USI */
	.gates = { 0x2044, 0x20a4, 0x2104, 0x2108 }, .ngates = 4,
	.qch = 0x3048, .div = 0x1824, .mux = 0x0120,
	.pins_pa = EXYNOS_GPIO_PERIC1_PA + GPP5, .pins_mask = GPP5_AF_MASK, .pins_want = 0x00220000u,
	.ipclk_mhz = 400, .bus_hz = 400000,
};
static struct hakios_hsi2c tele_af_bus = {
	.name = "cam-3m3-af", .regs_pa = 0x10890000,       /* I2C_CAM3 of PERIC1: no USI selector */
	.cmu_pa = EXYNOS_CMU_PERIC1_PA, .cmu_size = 0x4000,
	/* GATE_CLK_PERIC1_I2C_CAM3, its RSTNSYNC, IPCLK and PCLK; QCH_CON_I2C_CAM3; DIV_CLK_PERIC1_I2C_CAM3 */
	.gates = { 0x202c, 0x2010, 0x2078, 0x207c }, .ngates = 4,
	.qch = 0x3014, .div = 0x180c, .mux = 0x0120,
	.pins_pa = EXYNOS_GPIO_PERIC1_PA + GPC0, .pins_mask = GPC0_TELE_AF_MASK, .pins_want = 0x22000000u,
	.ipclk_mhz = 400, .bus_hz = 400000,
};
uint32_t cam_af = 1;             /* cam_s9_af */
bool af_ok;                      /* the stream's lens motor answered and is active */
uint32_t af_at = HAKIOS_CAMERA_NO_FOCUS;   /* where it was put, 0-1023 */
uint32_t af_pending = ~0u;       /* a position asked for, not yet written */

static struct hakios_hsi2c *
af_bus(void)
{
	return cur == &paths[REAR] ? &rear_af_bus : cur == &paths[TELE] ? &tele_af_bus : &front_af_bus;
}

/* the stream's lens motor's address: the tele's is 0x0F, the other two 0x0C */
static uint8_t
af_addr(void)
{
	return cur == &paths[TELE] ? AK737X_TELE : AK737X;
}

static bool
af_write(uint8_t reg, uint8_t value)
{
	uint8_t b[2] = { reg, value };

	return hakios_hsi2c_message(af_bus(), af_addr(), false, b, 2, true) == 0;
}

bool
af_move(uint32_t at)
{
	uint32_t p = (at > 1023 ? 1023 : at) * 511 / 1023;

	return af_write(0x00, (uint8_t)(p >> 1)) && af_write(0x01, (uint8_t)((p & 1) << 7));
}

/* the motor of the stream's camera up and at its first position; af_ok says whether it answered */
void
af_up(void)
{
	static bool mapped[NPATHS];
	int i = (int)(cur - paths);
	struct hakios_hsi2c *b = af_bus();
	uint8_t mode = 0xff;
	uint32_t error;

	af_ok = false;
	af_at = HAKIOS_CAMERA_NO_FOCUS;
	af_pending = ~0u;
	if (!cam_af) {
		return;
	}
	if (!mapped[i]) {
		if (!hakios_hsi2c_map(b, say)) {
			say("exynos_camera: af: %s: the lens motor's bus could not be mapped: no focus\n", cur->name);
			return;
		}
		mapped[i] = true;
	}
	hakios_hsi2c_power(b);
	if (i == REAR) {
		(void)hakios_exynos_gpio_field(GPIO_PERIC1_PA + GPC0, 8, GPC0_AF_MASK, 0x3300u);  /* hsi2c1-bus: pud 3 */
	} else if (i == TELE) {
		(void)hakios_exynos_gpio_field(GPIO_PERIC1_PA + GPC0, 8, GPC0_TELE_AF_MASK, 0x33000000u);     /* hsi2c3-bus: pud 3 */
	}
	hakios_hsi2c_reset(b);
	error = hakios_hsi2c_read_reg(b, af_addr(), AK737X_MODE, &mode, 1);
	if (error != 0) {
		say("exynos_camera: af: %s: THE LENS MOTOR DOES NOT ANSWER (AK737x at %#x on %s, %#x): no focus%s\n", cur->name,
		    af_addr(), b->name, error, i == REAR ? " (the module's OIS on the same bus is not powered: suspect it)" : "");
		rear_bus_look(b);
		return;
	}
	if (!af_move(AF_FIRST)) {
		say("exynos_camera: af: %s: the first position not taken: no focus\n", cur->name);
		return;
	}
	delay_for_interval(10, NSEC_PER_MSEC);  /* vendor_first_delay 10000 us (star2lte/starlte DT, AK737x) */
	if (!af_write(AK737X_MODE, AK737X_ACTIVE)) {
		say("exynos_camera: af: %s: active mode not taken: no focus\n", cur->name);
		return;
	}
	af_ok = true;
	af_at = AF_FIRST;
	say("exynos_camera: af: %s: the lens motor answers (mode %#x as found), active at %u of 1023\n", cur->name, mode,
	    AF_FIRST);
}

/* walked back towards its stop, asleep, its bus's pins inputs (before the supplies go) */
void
af_down(void)
{
	if (af_ok) {
		uint32_t at = af_at;

		while (at > AF_PARK) {
			at = at > AF_PARK + AF_PARK_STEP ? at - AF_PARK_STEP : AF_PARK;
			if (!af_move(at)) {
				break;
			}
			delay_for_interval(4, NSEC_PER_MSEC);
		}
		(void)af_write(AK737X_MODE, AK737X_SLEEP);
	}
	af_ok = false;
	af_at = HAKIOS_CAMERA_NO_FOCUS;
	if (cur == &paths[REAR]) {
		(void)hakios_exynos_gpio_field(GPIO_PERIC1_PA + GPC0, 0, GPC0_AF_MASK, 0);
		(void)hakios_exynos_gpio_field(GPIO_PERIC1_PA + GPC0, 8, GPC0_AF_MASK, 0);
	} else if (cur == &paths[TELE]) {
		(void)hakios_exynos_gpio_field(GPIO_PERIC1_PA + GPC0, 0, GPC0_TELE_AF_MASK, 0);     /* hsi2c3-bus-in */
		(void)hakios_exynos_gpio_field(GPIO_PERIC1_PA + GPC0, 8, GPC0_TELE_AF_MASK, 0);
	} else {
		(void)hakios_exynos_gpio_field(GPIO_PERIC1_PA + GPP5, 0, GPP5_AF_MASK, 0);
	}
}

#endif /* HAKIOS_DEVICE_IS_STAR2LTE */
