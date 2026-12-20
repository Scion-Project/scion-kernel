#define HAKIOS_SOC_FIXED
/*
 * The Galaxy S8's speaker (dreamlte, Exynos 8895; the Note8, greatlte, has the same): one Maxim MAX98506 amplifier at 0x31
 * on hsi2c_11 (USI03 of PERIC0, SDA gpd3-0, SCL gpd3-1), fed over I2S by ABOX's UAIF4, which drives both clocks (48 kHz,
 * 2 x 16 bits, the amplifier a slave). Only with boot-arg max98506=N, on a kernel built with the Exynos 8895's table
 * (socs/exynos8895: the bus's addresses and its USI v1 mode word). Original driver by Rafi Saputra (scion-greatlte, the
 * Note8), brought to the S8 by Wiktor Wdowiak (S8-iOS), where the speaker played with abox=8 max98506=3.
 *
 *   max98506=N         the first N of three steps (1 a look, 2 set up and muted, 3 handed to ABOX: on and off with UAIF4)
 *                      1 brings the bus up and reads REV_ID; 2 makes it an I2S slave of UAIF4, muted; 3 gives it to
 *                      ABOX's hook (sys/hakios.exynos_abox.h), whose UAIF4 start and stop turn it on and off
 *   max98506_gain=G    the speaker's gain, [4:0] of register 0x2D, 0 to 0x14 (0x14, the stock device tree's maxim,spk-gain)
 *   max98506_boost=B   the boost converter's voltage, [7:4] of register 0x37 (0x00 8.5 V, as S8-iOS had it; 0xF0 6.5 V)
 *
 * The bus (the S8's device tree, as scion-greatlte read it): the controller's input clock is the 26 MHz oscillator (the
 * mux MUX_CLKCMU_PERIC0_USI03_USER +0x01A0 at 0), no divider, 400 kHz; USI03's PCLK and SCLK gates +0x2058, +0x205C and
 * its Q-channel +0x302C in CMU_PERIC0; the USI's mode word usi_3, 3 ("hsi2c0_hsi2c1").
 *
 * Started on its own (STARTUP, as hakios.max98512.c is), not from hakios.input.c: that file is one of patch 1203's.
 */
#include <kern/clock.h>
#include <kern/locks.h>
#include <kern/startup.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <mach/mach_time.h>
#include <mach/mach_types.h>
#include <pexpert/pexpert.h>
#include <sys/errno.h>
#include <sys/hakios.exynos_abox.h>
#include <sys/hakios.exynos_hsi2c.h>
#include <sys/systm.h>
#include <sys/hakios.exynos_soc.h>
#include "hakios.drivers.h"      /* HAKIOS_EXYNOS_ABOX: ABOX's driver in this kernel */
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>

#define AMP_ADDR                0x31

/* the registers (Samsung's max98506.h) */
#define REG_DAI_CLK_MODE1       0x1A
#define REG_DAI_CLK_MODE2       0x1B
#define REG_TDM_SLOT_SELECT     0x1F
#define REG_FORMAT              0x20
#define REG_TDM_SLOT            0x21
#define REG_DOUT_HIZ1           0x27
#define REG_DOUT_HIZ2           0x28
#define REG_DOUT_HIZ3           0x29
#define REG_DOUT_HIZ4           0x2A
#define REG_FILTERS             0x2C
#define REG_GAIN                0x2D
#define REG_GAIN_RAMPING        0x2E
#define REG_SPK_AMP             0x2F
#define REG_ALC_CONFIG          0x34
#define REG_BOOST_CONV          0x35
#define REG_BLOCK_ENABLE        0x36
#define REG_CONFIGURATION       0x37
#define REG_GLOBAL_ENABLE       0x38
#define REG_BOOST_LIMITER       0x3A
#define REG_REV_ID              0xFF

#define GLOBAL_EN               0x80
#define GAIN_MAX                0x14
#define TRIES                   3
#define RAMP_US                 16000u          /* the gain's ramp down before the amplifier is off */

static struct hakios_hsi2c bus = {
	.name = "max98506",
	.regs_pa = EXYNOS_PERIC0_HSI2C11_PA,                    /* hsi2c_11@104A0000, of USI03 */
	.usi_mode_pa = EXYNOS_PERIC0_USI03_MODE_PA,              /* usi_3@1042100C */
	.usi_mode = EXYNOS_PERIC0_USI03_USI_MODE,
	.cmu_pa = EXYNOS_CMU_PERIC0_PA, .cmu_size = 0x4000,       /* CMU_PERIC0 */
	.gates = { 0x2058, 0x205C }, .ngates = 2,               /* USI03's PCLK and SCLK */
	.qch = 0x302C,                                          /* QCH_CON_USI03_QCH */
	.div = 0, .mux = 0x01A0,                                /* MUX_CLKCMU_PERIC0_USI03_USER (0: the oscillator) */
	.pins_pa = EXYNOS_GPIO_PERIC0_PA + 0x60,                /* bank gpd3: SDA pin 0, SCL pin 1 */
	.pins_mask = 0xffu, .pins_want = 0x22u,
	.ipclk_mhz = 26, .bus_hz = 400000,
};

static LCK_GRP_DECLARE(max98506_lock_group, "max98506");
static LCK_MTX_DECLARE(bus_lock, &max98506_lock_group);
static LCK_MTX_DECLARE(amp_lock, &max98506_lock_group);

static uint8_t rev_id;
static uint8_t spk_gain = GAIN_MAX;     /* max98506_gain */
static uint8_t spk_boost = 0x00;        /* max98506_boost */
static bool playing, configured;

static uint64_t
deadline_us(uint64_t us)
{
	uint64_t interval;

	nanoseconds_to_absolutetime(us * NSEC_PER_USEC, &interval);
	return mach_absolute_time() + interval;
}

static uint32_t
reg_read(uint8_t reg, uint8_t *val)
{
	uint32_t err = 1;

	for (int i = 0; i < TRIES && err != 0; i++) {
		lck_mtx_lock(&bus_lock);
		err = hakios_hsi2c_read_reg(&bus, AMP_ADDR, reg, val, 1);
		lck_mtx_unlock(&bus_lock);
	}
	return err;
}

static uint32_t
reg_write(uint8_t reg, uint8_t val)
{
	uint32_t err = 1;
	uint8_t buf[2] = { reg, val };

	for (int i = 0; i < TRIES && err != 0; i++) {
		lck_mtx_lock(&bus_lock);
		err = hakios_hsi2c_message(&bus, AMP_ADDR, false, buf, 2, true);
		lck_mtx_unlock(&bus_lock);
	}
	return err;
}

/* a register written and read back: the bits of `mask` must read as written */
static bool
set_mask(uint8_t reg, uint8_t val, uint8_t mask)
{
	uint8_t rb = 0;

	if (reg_write(reg, val) != 0 || reg_read(reg, &rb) != 0 || (rb & mask) != (val & mask)) {
		say("max98506: register %#04x: wrote %#04x, reads %#04x (mask %#04x)\n", reg, val, rb, mask);
		return false;
	}
	return true;
}

static bool
set(uint8_t reg, uint8_t val)
{
	return set_mask(reg, val, 0xFF);
}

/*
 * As UAIF4 sends: 48 kHz, 2 x 16 bits of I2S (32 BCLKs a frame), the amplifier a slave of both clocks, the two channels
 * summed and halved into its one speaker; the rest as the stock device tree's maxim,registers-of-amp.
 */
static bool
configure(void)
{
	uint8_t zcd = rev_id != 0x80 ? 0x01 : 0x00;

	return set_mask(REG_GLOBAL_ENABLE, 0x00, GLOBAL_EN) &&
	       set_mask(REG_DAI_CLK_MODE1, 0x46, 0x40) &&      /* the clock from BCLK (bit 6; the rest reads 0 on revision 0x80) */
	       set(REG_DAI_CLK_MODE2, 0x80) &&                 /* 48 kHz, a slave, 32 BCLKs a frame */
	       set(REG_FORMAT, 0x42) &&                        /* 16 bits, I2S (one BCLK's delay) */
	       set(REG_TDM_SLOT_SELECT, 0x00) &&
	       set(REG_TDM_SLOT, 0xC0) &&
	       set(REG_DOUT_HIZ1, 0xFF) && set(REG_DOUT_HIZ2, 0xFF) && set(REG_DOUT_HIZ3, 0xFF) && set(REG_DOUT_HIZ4, 0xF0) &&
	       set(REG_FILTERS, 0xD9) &&
	       set_mask(REG_GAIN, (uint8_t)(0x60 | (spk_gain & 0x1F)), 0x7F) &&    /* DIV2_SUMMED_DAI and the gain */
	       set_mask(REG_GAIN_RAMPING, (uint8_t)(0x02 | zcd), 0x03) &&
	       set_mask(REG_SPK_AMP, 0x00, 0x03) &&
	       set(REG_ALC_CONFIG, 0x12) &&
	       reg_write(0x0E, 0xFF) == 0 && reg_write(0x0F, 0xFF) == 0 && reg_write(0x10, 0xFF) == 0 &&   /* the flags' masks */
	       set(REG_BOOST_CONV, 0x01) &&
	       set_mask(REG_BLOCK_ENABLE, 0x90, 0xF0) &&        /* BST_EN, SPK_EN */
	       set(REG_CONFIGURATION, spk_boost) &&
	       set(REG_BOOST_LIMITER, 0xF8);
}

static int
amp_start(uint32_t rate, uint32_t slot_bits, uint32_t channels)
{
	int err = 0;

	if (rate != 48000 || slot_bits != 16 || channels != 2) {
		say("max98506: %u Hz, %u bits, %u channels: not what it is set up for\n", rate, slot_bits, channels);
		return EINVAL;
	}
	lck_mtx_lock(&amp_lock);
	if (!configured && !(configured = configure())) {
		err = EIO;
	} else if (reg_write(REG_GLOBAL_ENABLE, GLOBAL_EN) != 0) {
		err = EIO;
	} else {
		playing = true;
	}
	lck_mtx_unlock(&amp_lock);
	return err;
}

static void
amp_stop(void)
{
	lck_mtx_lock(&amp_lock);
	if (playing) {
		if (reg_write(REG_GLOBAL_ENABLE, 0x00) != 0) {
			say("max98506: GLOBAL_ENABLE could not be cleared\n");
		}
		for (uint64_t until = deadline_us(RAMP_US); mach_absolute_time() < until;) {
		}
		playing = false;
	}
	lck_mtx_unlock(&amp_lock);
}

static void
amp_status(const char *when)
{
	static const uint8_t regs[] = { 0x02, 0x03, 0x04, 0x1A, 0x1B, 0x20, 0x21, 0x2D, 0x2E, 0x36, 0x37, 0x38 };
	char line[160];
	size_t off = 0;

	for (unsigned i = 0; i < sizeof(regs) && off < sizeof(line); i++) {
		uint8_t v = 0;

		off += (size_t)snprintf(line + off, sizeof(line) - off, reg_read(regs[i], &v) == 0 ? " %02x:%02x" : " %02x:??",
		    regs[i], v);
	}
	say("max98506: %s:%s\n", when, line);
}

static const struct hakios_abox_amp amp_hook = {
	.name = "max98506", .start = amp_start, .stop = amp_stop, .status = amp_status,
};

static void
amp_thread(void *arg, __unused wait_result_t result)
{
	uint32_t steps = (uint32_t)(uintptr_t)arg, err;

	say("max98506: 1: hsi2c_11 (%#llx, USI03 of PERIC0), the amplifier at %#x\n", (unsigned long long)bus.regs_pa, AMP_ADDR);
	if (!hakios_hsi2c_map(&bus, say)) {
		goto out;
	}
	lck_mtx_lock(&bus_lock);
	hakios_hsi2c_power(&bus);
	hakios_hsi2c_reset(&bus);
	lck_mtx_unlock(&bus_lock);
	err = reg_read(REG_REV_ID, &rev_id);
	if (err != 0 || rev_id == 0 || rev_id == 0xFF) {
		say("max98506: 1: no answer (error %#x, the bus's last %#x, REV_ID %#x)\n", err, bus.last_error, rev_id);
		goto out;
	}
	say("max98506: 1: REV_ID %#04x\n", rev_id);
	if (steps < 2) {
		goto out;
	}
	lck_mtx_lock(&amp_lock);
	configured = configure();
	lck_mtx_unlock(&amp_lock);
	say("max98506: 2: an I2S slave, 48 kHz, 16 bits, muted: %s\n", configured ? "set up" : "FAILED");
	if (!configured || steps < 3) {
		goto out;
	}
	say("max98506: 3: handed to ABOX's UAIF4 (gain %#04x, boost %#04x)\n", spk_gain, spk_boost);
	hakios_abox_set_amp(&amp_hook);
#ifndef HAKIOS_EXYNOS_ABOX
	say("max98506: 3: this kernel has no ABOX driver: nothing will turn the amplifier on\n");
#endif
out:
	thread_terminate(current_thread());
}

__startup_func
static void
max98506_init(void)
{
	uint32_t steps = 0, v = 0;
	thread_t thread;

	if (!PE_parse_boot_argn("max98506", &steps, sizeof(steps)) || steps == 0) {
		return;
	}
	if (pe_arm_get_soc_base_phys() != EXYNOS_SOC_BASE_PA) {
		return;                 /* not the SoC this kernel's table is */
	}
	if (PE_parse_boot_argn("max98506_gain", &v, sizeof(v)) && v <= GAIN_MAX) {
		spk_gain = (uint8_t)v;
	}
	if (PE_parse_boot_argn("max98506_boost", &v, sizeof(v)) && v <= 0xFF) {
		spk_boost = (uint8_t)(v & 0xF0);
	}
	if (kernel_thread_start(amp_thread, (void *)(uintptr_t)(steps > 3 ? 3 : steps), &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
	}
}
STARTUP(EARLY_BOOT, STARTUP_RANK_LAST, max98506_init);
