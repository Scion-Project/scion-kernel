/*
 * The Pixel 10's camera flash as a flashlight: Texas Instruments' LM3644 with the flash's two LEDs, at 0x63 on I2C
 * bus 7, switched on as a chip by one pad of the SoC (its enable, HWEN). The chip is plain C beside this file
 * (hakios.lm3644.h: which writes are ever made, the 100 mA cap, the faults), run on a computer against a model
 * (tools/lm3644-test.sh). This file is where the chip is on this phone, its enable pad, the device node and the
 * policy. The bus and the pad are asked of hakios.lga_i2c.c and hakios.lga_gpio.c, so lga_cpm=3, lga_gpio=2 and
 * lga_i2c=3 have to be there too.
 *
 *   lga_flash=1   a look: the enable pad high, the chip's ID and registers read and said, the pad low again.
 *                 Nothing is written to the chip
 *   lga_flash=2   ... then LED1 lit for lga_flash_ms (default 1000, 200 to 3000) at code 8 (12 mA; 24 mA on the
 *                 LM3644TT), dark, a second's gap, LED2 the same, and the pad low
 *   lga_flash=3   the look, then the light for iOS until the run ends: /dev/hakios-torch takes a level of 0 to
 *                 1000 (a 32-bit number, 0 off) and a read gives what is lit, as on the Galaxy S9
 *                 (hakios.s2mpb02_torch.c). Full level is lga_flash_ma for each LED (default 50, 1 to 100), both
 *                 lit; on for lga_flash_max_s at a time at most (default 30, never more than 120), and out when
 *                 the chip reports a fault (it is asked once a second while lit)
 * Nothing is touched without lga_flash=. While nothing is lit the enable pad is low: the chip is then shut down and
 * the LEDs are out whatever its registers held, and every lighting starts from the chip's reset state.
 *
 * The enable pad is the SoC's, so a restart puts the light out whatever happened; a panic while lit leaves it on
 * until then (the torch has no time-out in the chip).
 *
 * Not done here: the flash for a photograph (flash mode and its strobe pin: the cameras come first), the battery's
 * temperature as a reason to stay dark (the S9's driver has it; the chip's own thermal flags are what is used here),
 * and the two LEDs at different levels (they are probably a warm and a cool one).
 *
 * Sources: the phone's stock device tree, Google's factory image CP3A.261005.005 (flash@0 "flash-lm3644": bus, 0x63,
 * enable-gpios lsios pad 22, a power-up sequence of the enable alone); hakios.lm3644.h for the chip. The two-LED test
 * of lga_flash=2 follows the one Anders Madsen's Pixel 10 Pro port ran on its phone (MIT; NOTICE): a fact, no code.
 * Not run on a phone.
 */

#include <stdint.h>
#include <kern/clock.h>
#include <kern/locks.h>
#include <kern/startup.h>
#include <kern/thread.h>
#include <kern/thread_call.h>
#include <libkern/libkern.h>
#include <mach/mach_time.h>
#include <mach/mach_types.h>
#include <miscfs/devfs/devfs.h>
#include <pexpert/pexpert.h>
#include <sys/conf.h>
#include <sys/systm.h>
#include <sys/uio.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include "hakios.cpm_msg.h"
#include "hakios.dev_strict.h"
#include "hakios.lga_cpm.h"
#include "hakios.lga_gpio.h"
#include "hakios.lga_i2c.h"
#include "hakios.lm3644.h"

#define FLASH_BUS               7
#define ENABLE_BANK             LGA_GPIO_LSIOS
#define ENABLE_PAD              22
#define ENABLE_SETTLE_MS        2               /* from the enable high to the first message */
#define START_WAIT_MS           1500            /* after the bus's own start */
#define TEST_CODE               8
#define FULL_MA_DEFAULT         50
#define MAX_S_DEFAULT           30
#define MAX_S_CAP               120

static LCK_GRP_DECLARE(flash_group, "hakios.lga_flash");
static LCK_MTX_DECLARE(flash_lock, &flash_group);        /* the chip, the pad and what is lit */
static thread_call_t start_call;
static uint32_t mode, full_ua = FULL_MA_DEFAULT * 1000, max_s = MAX_S_DEFAULT;
static uint32_t lit;                    /* the level iOS asked for and got, 0 to 1000 */
static uint64_t lit_since;
static struct lm3644_state chip;

static const char *
chip_rd(void *ctx __unused, uint8_t reg, uint8_t *value)
{
	return hakios_lga_i2c_transfer(FLASH_BUS, LM3644_ADDR, &reg, 1, value, 1);
}

static const char *
chip_wr(void *ctx __unused, uint8_t reg, uint8_t value)
{
	const uint8_t message[2] = { reg, value };
	return hakios_lga_i2c_transfer(FLASH_BUS, LM3644_ADDR, message, 2, NULL, 0);
}

static const struct lm3644 flash = { chip_rd, chip_wr, NULL };

/* the chip shut down by its pad: the LEDs out, its registers back at reset */
static void
pad_low(void)
{
	const char *why = hakios_lga_gpio_drive(ENABLE_BANK, ENABLE_PAD, false);
	if (why != NULL) {
		say("lga_flash: the enable pad could not be driven low: %s\n", why);
	}
}

/* NULL with the chip powered and known (chip filled in), else why not, with the pad low again */
static const char *
wake(void)
{
	const char *why = hakios_lga_cpm_power_set(CPM_SS_LSIO_S, true);
	if (why == NULL) {
		why = hakios_lga_cpm_domain(CPM_PD_LSIO_S, CPM_PD_LSIO_CLI, true);
	}
	if (why == NULL) {
		why = hakios_lga_gpio_function(ENABLE_BANK, ENABLE_PAD, LGA_PAD_PLAIN);
	}
	if (why == NULL) {
		why = hakios_lga_gpio_drive(ENABLE_BANK, ENABLE_PAD, true);
	}
	if (why != NULL) {
		return why;
	}
	delay_for_interval(ENABLE_SETTLE_MS, NSEC_PER_MSEC);
	why = lm3644_look(&flash, &chip);
	if (why != NULL) {
		pad_low();
	}
	return why;
}

/* with the lock held: out, and the chip shut down */
static void
dark(void)
{
	if (lit != 0) {
		const char *why = lm3644_dark(&flash);
		if (why != NULL) {
			say("lga_flash: standby was not taken (%s): the enable pad puts it out\n", why);
		}
	}
	pad_low();
	lit = 0;
}

/* with the lock held: both LEDs at a level of 1 to 1000; NULL when lit */
static const char *
light(uint32_t level)
{
	bool was_lit = lit != 0;
	const char *why = was_lit ? NULL : wake();
	if (why == NULL) {
		int code = lm3644_code(chip.tt, (uint32_t)((uint64_t)full_ua * level / 1000));
		why = lm3644_light(&flash, &chip, LM3644_LEDS, (uint8_t)(code < 0 ? 0 : code));
	}
	if (why != NULL) {
		lit = 1;                /* so that dark() also asks for standby */
		dark();
		return why;
	}
	if (!was_lit) {
		lit_since = mach_absolute_time();
	}
	lit = level;
	return NULL;
}

static int
torch_write(dev_t dev __unused, struct uio *uio, int ioflag __unused)
{
	uint32_t level = 0;
	const char *why = NULL;
	int error = uio_resid(uio) == sizeof(level) ? uiomove((caddr_t)&level, sizeof(level), uio) : EINVAL;
	if (error != 0) {
		return error;
	}
	if (level > 1000) {
		return EINVAL;
	}
	lck_mtx_lock(&flash_lock);
	if (level == 0) {
		dark();
	} else {
		why = light(level);
	}
	lck_mtx_unlock(&flash_lock);
	if (why != NULL) {
		say("lga_flash: not lit: %s\n", why);
		return EIO;
	}
	return 0;
}

static int
torch_read(dev_t dev __unused, struct uio *uio, int ioflag __unused)
{
	uint32_t level = lit;
	return uiomove((caddr_t)&level, sizeof(level), uio);
}

static int
torch_close(dev_t dev __unused, int flags __unused, int type __unused, struct proc *p __unused)
{
	return 0;
}

/* hakios_dev_strict=1: /dev/hakios-torch is opened only by root and by mediaserverd, as on the S9 */
static int
torch_open(dev_t dev __unused, int flags __unused, int type __unused, struct proc *p __unused)
{
	static const char *const programs[] = { "/usr/sbin/mediaserverd", NULL };
	return hakios_dev_open_check("/dev/hakios-torch", programs) != 0 ? EPERM : 0;
}

static const struct cdevsw torch_cdevsw = {
	.d_open = torch_open, .d_close = torch_close, .d_read = torch_read, .d_write = torch_write,
	.d_ioctl = eno_ioctl, .d_stop = eno_stop, .d_reset = eno_reset, .d_select = eno_select,
	.d_mmap = eno_mmap, .d_strategy = eno_strat, .d_type = 0
};

/* lga_flash=2: one LED for a while at the test code */
static void
test(uint8_t led, uint32_t ms)
{
	const char *why = lm3644_light(&flash, &chip, led, TEST_CODE);
	if (why != NULL) {
		say("lga_flash: LED%u not lit: %s\n", led == LM3644_EN_LED1 ? 1 : 2, why);
		return;
	}
	say("lga_flash: LED%u lit for %u ms at %u uA\n", led == LM3644_EN_LED1 ? 1 : 2, ms, lm3644_ua(chip.tt, TEST_CODE));
	delay_for_interval(ms, NSEC_PER_MSEC);
	why = lm3644_dark(&flash);
	if (why != NULL) {
		say("lga_flash: standby was not taken (%s): the enable pad puts it out\n", why);
		pad_low();
	}
}

/* lga_flash=3: out when it has been on for too long or the chip reports a fault. Never returns. */
static void
watch(void)
{
	for (unsigned tick = 0;; tick++) {
		delay_for_interval(100, NSEC_PER_MSEC);
		lck_mtx_lock(&flash_lock);
		if (lit != 0) {
			uint64_t on_ns;
			uint8_t f1 = 0, f2 = 0;
			absolutetime_to_nanoseconds(mach_absolute_time() - lit_since, &on_ns);
			if (on_ns / NSEC_PER_SEC >= max_s) {
				say("lga_flash: on for %u s: out, until it is asked for anew\n", max_s);
				dark();
			} else if (tick % 10 == 0 && (chip_rd(NULL, LM3644_FLAGS1, &f1) != NULL || chip_rd(NULL, LM3644_FLAGS2, &f2) != NULL ||
			    (f1 & LM3644_F1_FAULT) != 0 || (f2 & LM3644_F2_FAULT) != 0)) {
				say("lga_flash: the chip reports a fault or does not answer (flags %x, %x): out\n", f1, f2);
				dark();
			}
		}
		lck_mtx_unlock(&flash_lock);
	}
}

static void
service(void *arg __unused, wait_result_t result __unused)
{
	uint32_t ms = 1000, ma = FULL_MA_DEFAULT;
	lck_mtx_lock(&flash_lock);
	const char *why = wake();
	if (why != NULL) {
		say("lga_flash: %s: nothing more\n", why);
		goto out;
	}
	say("lga_flash: an LM3644%s (ID %x): enable %x, torch codes %x and %x, flags %x and %x\n", chip.tt ? "TT" : "", chip.device,
	    chip.enable, chip.torch1, chip.torch2, chip.flags1, chip.flags2);
	if (mode == 2 && chip.enable != LM3644_EN_RESET) {
		say("lga_flash: the enable register is not as after reset: not lit\n");
	} else if (mode == 2) {
		PE_parse_boot_argn("lga_flash_ms", &ms, sizeof(ms));
		ms = ms < 200 ? 200 : ms > 3000 ? 3000 : ms;
		test(LM3644_EN_LED1, ms);
		delay_for_interval(1000, NSEC_PER_MSEC);
		test(LM3644_EN_LED2, ms);
	}
	pad_low();
	if (mode < 3) {
		goto out;
	}
	PE_parse_boot_argn("lga_flash_ma", &ma, sizeof(ma));
	PE_parse_boot_argn("lga_flash_max_s", &max_s, sizeof(max_s));
	ma = ma == 0 ? FULL_MA_DEFAULT : ma > LM3644_UA_MAX / 1000 ? LM3644_UA_MAX / 1000 : ma;
	full_ua = ma * 1000;
	max_s = max_s == 0 ? MAX_S_DEFAULT : max_s > MAX_S_CAP ? MAX_S_CAP : max_s;
	int major = cdevsw_add(-1, &torch_cdevsw);
	if (major < 0 || devfs_make_node(makedev(major, 0), DEVFS_CHAR, UID_ROOT, GID_WHEEL, 0666, "hakios-torch") == NULL) {
		say("lga_flash: /dev/hakios-torch cannot be made\n");
		goto out;
	}
	say("lga_flash: /dev/hakios-torch: the flashlight for iOS, %u mA an LED at full level, %u s at a time at most\n", ma, max_s);
	lck_mtx_unlock(&flash_lock);
	watch();
out:
	lck_mtx_unlock(&flash_lock);
	thread_terminate(current_thread());
}

static void
start(thread_call_param_t p0 __unused, thread_call_param_t p1 __unused)
{
	thread_t thread;
	if (kernel_thread_start(service, NULL, &thread) != KERN_SUCCESS) {
		say("lga_flash: no thread to work in: nothing started\n");
		return;
	}
	thread_deallocate(thread);
}

__startup_func
static void
lga_flash_init(void)
{
	uint64_t deadline;
	if (!PE_parse_boot_argn("lga_flash", &mode, sizeof(mode)) || mode == 0) {
		return;
	}
	start_call = thread_call_allocate(start, NULL);
	if (start_call == NULL) {
		say("lga_flash: no call to start from: nothing started\n");
		return;
	}
	clock_interval_to_deadline(START_WAIT_MS, NSEC_PER_MSEC, &deadline);
	thread_call_enter_delayed(start_call, deadline);
}
STARTUP(EARLY_BOOT, STARTUP_RANK_LAST, lga_flash_init);
