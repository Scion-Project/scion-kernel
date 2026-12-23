/* SPDX-License-Identifier: MIT-0 */
/*
 * The Pixel 10's GNSS receiver: Samsung's S5540 ("KEPLER") on SPI bus 6, as a pipe of bytes for user space. What goes
 * over the wire and when is plain C beside this file (hakios.kepler_link.h), run on a computer against a made-up chip
 * (tools/kepler-link-test.sh). This file is where the chip is on this phone, its power as far as it may be looked at,
 * and the device. The bus and the pads are asked of hakios.lga_spi.c and hakios.lga_gpio.c, so lga_cpm=3, lga_gpio=2
 * and lga_spi=3 have to be there too.
 *
 *   lga_gnss=0   off, as any number not here
 *   lga_gnss=1   a look, once: whether the chip's two supplies are on, and how its two lines are. Nothing switched
 *   lga_gnss=2   /dev/hakios-kepler (the default). Nothing is touched before somebody opens it
 *
 * /dev/hakios-kepler, root only, one program at a time:
 *   open()    the supplies looked at, the bus and the two lines set up; ENXIO when one of that fails (the log says which)
 *   read()    the bytes the chip sent, in order. Waits for some, or EWOULDBLOCK with O_NONBLOCK. When nobody reads for
 *             long, whole pieces are lost: what runs over the pipe has a checksum of its own (tools/ios27/gnss/kepler)
 *   write()   one message of 1 to 4096 bytes. Returns when it is on the wire; ETIMEDOUT when the chip did not answer
 *             within 5 s, EIO when the bus or a pad failed, EBUSY while another write is under way
 *   close()   the thread stops, the phone's line is left low
 *
 * What it does not do, and why (docs/pixel10-gnss.md has the whole of it):
 *   - it does not start the chip. The chip has no firmware of its own: Google's phone hands it over through the modem
 *     (the S5400 loads and starts it over a link of its own), and its reset is the modem's too. Until the modem's
 *     driver has done this (drivers/modem/s5400, s5400=7), the chip's line stays low and a write ends in ETIMEDOUT
 *   - it switches no supply. Both are the PMIC's (LDO9S the core, LDO12S the pads). When the PMIC says one of them is off,
 *     open() stops there: the pads of a chip without power must not be driven
 *   - it takes no interrupt. The chip's line is looked at from a thread, only while the device is open: every 2 ms for a
 *     while after something moved, else every 10 ms
 * What the chip says is where the phone is. It is never in the log: counts only.
 *
 * Sources: the phone's stock device tree, Google's factory image CP4A.261205.008.B3 ("samsung,exynos-gnss" with its two
 * lines, "samsung,gnss-spi" on the bus of 0x3bf63000, "L9S_GNSS_CORE", "L12S_GNSS_VDDIO"). Not run on a phone.
 */

#include <stdint.h>
#include <string.h>
#include <kern/clock.h>
#include <kern/locks.h>
#include <kern/startup.h>
#include <kern/thread.h>
#include <kern/thread_call.h>
#include <mach/mach_time.h>
#include <mach/mach_types.h>
#include <machine/machine_routines.h>
#include <miscfs/devfs/devfs.h>
#include <pexpert/pexpert.h>
#include <sys/conf.h>
#include <sys/errno.h>
#include <sys/param.h>
#include <sys/proc.h>
#include <sys/systm.h>
#include <sys/uio.h>
#include <sys/vnode.h>          /* IO_NDELAY */
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include "hakios.cpm_msg.h"
#include "hakios.kepler_link.h"
#include "hakios.lga_cpm.h"
#include "hakios.lga_gpio.h"
#include "hakios.lga_spi.h"

#define GNSS_NODE               "hakios-kepler"
#define GNSS_BUS                6
#define CHIP_LINE_PAD           0x14            /* cpm, XCPM_EINT_3: "gnss2ap_host_req", pulled down */
#define OUR_LINE_PAD            0x12            /* lsioe, XLSIOE_CLI10_PIN2: "ap2gnss_mcu_req" */
#define START_WAIT_MS           2000            /* after the CPM's, the pads' and the bus's own start */
#define RING                    (64u * 1024)
#define BUSY_LOOK_MS            2
#define IDLE_LOOK_MS            10
#define BUSY_LOOKS              100             /* quick looks after the last byte */
#define TROUBLE_LOOK_MS         1000            /* the bus failed, or the line is high with nobody on the wire */

enum { MODE_OFF, MODE_LOOK, MODE_DEVICE, MODES };

static uint32_t mode;
static thread_call_t start_call;
static LCK_GRP_DECLARE(gnss_group, "hakios.lga_gnss");
static LCK_MTX_DECLARE(gnss_lock, &gnss_group);         /* everything below but the wire, which is the thread's */

static struct {
	bool open, stop, running;
	uint8_t ring[RING];
	uint32_t head, tail;                    /* counts of bytes; the difference is what is in it */
	uint8_t message[KEPLER_SEND_MAX];
	uint32_t message_n;                     /* not 0: a message for the thread to send */
	bool writing;                           /* from a write's start to its end */
	int answer;                             /* the errno of the last message */
	uint64_t in, out, lost;
	uint32_t silent;
} gnss;

static struct kepler_link wire;

/* ---- the chip's two lines and its bus ---------------------------------------------------------------------------- */

static const char *
chip_line(void *ctx __unused, bool *high)
{
	struct lga_pad_state s;
	if (gnss.stop) {                        /* a message that is waited for ends with the device's close */
		return "the device is being closed";
	}
	const char *why = hakios_lga_gpio_read(LGA_GPIO_CPM, CHIP_LINE_PAD, &s);
	*high = why == NULL && s.level;
	return why;
}

static const char *
our_line(void *ctx __unused, bool high)
{
	return hakios_lga_gpio_drive(LGA_GPIO_LSIOE, OUR_LINE_PAD, high);
}

static const char *
shift(void *ctx __unused, const uint8_t *out, uint8_t *in, size_t n)
{
	static const struct dw_ssi_mode spi = { KEPLER_SPI_HZ, false, false, false };
	return hakios_lga_spi_transfer(GNSS_BUS, &spi, out, in, n);
}

static void
wait_us(void *ctx __unused, uint32_t us)
{
	delay_for_interval(us, NSEC_PER_USEC);
}

static void
got(void *ctx __unused, const uint8_t *bytes, size_t n)
{
	lck_mtx_lock(&gnss_lock);
	if (RING - (gnss.head - gnss.tail) < n) {
		gnss.lost += n;
	} else {
		for (size_t i = 0; i < n; i++) {
			gnss.ring[gnss.head++ % RING] = bytes[i];
		}
		wakeup(&gnss.head);
	}
	gnss.in += n;
	lck_mtx_unlock(&gnss_lock);
}

/* false only if the PMIC says one is off; a PMIC that cannot be asked does not stop anything. Said the first time */
static bool
supplies_ok(void)
{
	static const struct { uint16_t rail; const char *name; } supplies[] = {
		{ CPM_PMIC_LDO_S(9), "LDO9S (the chip's core)" }, { CPM_PMIC_LDO_S(12), "LDO12S (its pads)" },
	};
	static bool said;
	bool ok = true;
	for (unsigned i = 0; i < sizeof(supplies) / sizeof(supplies[0]); i++) {
		bool on = false;
		const char *why = hakios_lga_cpm_rail_is_on(supplies[i].rail, &on);
		if (!said) {
			say("lga_gnss: is %s on? %s\n", supplies[i].name, why != NULL ? why : on ? "yes" : "no");
		}
		ok = ok && (why != NULL || on);
	}
	said = true;
	return ok;
}

/* the supplies looked at, the phone's line low before anything else, the chip's line let in, the bus */
static const char *
bring_up(void)
{
	const char *why;
	if (!supplies_ok()) {
		return "the chip has no power, and nothing here switches a supply";
	}
	why = hakios_lga_cpm_power_set(CPM_SS_LSIO_E, true);
	if (why == NULL) {
		why = hakios_lga_cpm_domain(CPM_PD_LSIO_E, CPM_PD_LSIO_CLI, true);
	}
	if (why == NULL) {
		why = hakios_lga_gpio_function(LGA_GPIO_LSIOE, OUR_LINE_PAD, LGA_PAD_PLAIN);
	}
	if (why == NULL) {
		why = our_line(NULL, false);
	}
	if (why == NULL) {
		why = hakios_lga_gpio_input(LGA_GPIO_CPM, CHIP_LINE_PAD);
	}
	return why != NULL ? why : hakios_lga_spi_open(GNSS_BUS);
}

/* ---- the thread, from open() to close() -------------------------------------------------------------------------- */

static int
errno_of(enum kepler_end end)
{
	switch (end) {
	case KEPLER_DONE:       return 0;
	case KEPLER_SILENT:     return ETIMEDOUT;
	case KEPLER_REFUSED:    return EINVAL;
	default:                return EIO;
	}
}

/* what went wrong, said once for as long as it stays the same */
static void
say_trouble(const char *why)
{
	static const char *last;
	if (why != NULL && why != last && !gnss.stop) {
		say("lga_gnss: %s\n", why);
	}
	last = why;
}

/* the message a write() left, on the wire or not; the writer is told */
static void
send_message(void)
{
	const char *why = NULL;
	enum kepler_end end = kepler_send(&wire, gnss.message, gnss.message_n, &why);   /* the writer waits: nobody else has it */
	if (end == KEPLER_SILENT) {
		why = "the chip does not answer the phone's line: not started by the modem, or asleep";
	}
	say_trouble(why);
	lck_mtx_lock(&gnss_lock);
	gnss.answer = errno_of(end);
	gnss.out += end == KEPLER_DONE ? gnss.message_n : 0;
	gnss.silent += end == KEPLER_SILENT;
	gnss.message_n = 0;
	wakeup(&gnss.answer);
	lck_mtx_unlock(&gnss_lock);
}

/* how long to wait before the next look */
static uint32_t
look(void)
{
	static uint32_t quick;
	const char *why = NULL;
	size_t n = 0;
	enum kepler_end end = kepler_receive(&wire, &n, &why);
	if (end == KEPLER_NOBODY) {
		why = "the chip's line is high and the bus reads nothing but one value";
	}
	if (end != KEPLER_DONE) {
		say_trouble(why);
		return TROUBLE_LOOK_MS;
	}
	if (n >= KEPLER_TURN) {
		return 0;
	}
	quick = n != 0 ? BUSY_LOOKS : quick != 0 ? quick - 1 : 0;
	return quick != 0 ? BUSY_LOOK_MS : IDLE_LOOK_MS;
}

static void
serve(void *arg __unused, wait_result_t result __unused)
{
	lck_mtx_lock(&gnss_lock);
	while (!gnss.stop) {
		uint32_t wait_ms = 0;
		bool message = gnss.message_n != 0;
		lck_mtx_unlock(&gnss_lock);
		if (message) {
			send_message();
		} else {
			wait_ms = look();
		}
		lck_mtx_lock(&gnss_lock);
		if (wait_ms != 0 && !gnss.stop && gnss.message_n == 0) {
			struct timespec ts = { wait_ms / 1000, (long)(wait_ms % 1000) * (long)NSEC_PER_MSEC };
			(void)msleep(&gnss.message_n, &gnss_lock, PWAIT, GNSS_NODE, &ts);
		}
	}
	if (gnss.message_n != 0) {              /* written as the device was closed */
		gnss.answer = EIO;
		gnss.message_n = 0;
		wakeup(&gnss.answer);
	}
	gnss.running = false;
	wakeup(&gnss.running);
	lck_mtx_unlock(&gnss_lock);
	thread_terminate(current_thread());
}

/* ---- the device -------------------------------------------------------------------------------------------------- */

static int
gnss_open(dev_t dev __unused, int flags __unused, int type __unused, proc_t p __unused)
{
	static const char *last;
	thread_t thread;
	const char *why;

	lck_mtx_lock(&gnss_lock);
	if (gnss.open) {
		lck_mtx_unlock(&gnss_lock);
		return EBUSY;
	}
	gnss.open = true;
	gnss.stop = false;
	gnss.head = gnss.tail = 0;
	gnss.in = gnss.out = gnss.lost = 0;
	gnss.silent = 0;
	lck_mtx_unlock(&gnss_lock);

	why = bring_up();
	if (why == NULL) {
		wire.chip_line = chip_line;
		wire.our_line = our_line;
		wire.shift = shift;
		wire.wait_us = wait_us;
		wire.got = got;
		gnss.running = true;
		if (kernel_thread_start(serve, NULL, &thread) == KERN_SUCCESS) {
			thread_deallocate(thread);
		} else {
			gnss.running = false;
			why = "no thread to serve it from";
		}
	}
	if (why != NULL && why != last) {
		say("lga_gnss: /dev/" GNSS_NODE " cannot be opened: %s\n", why);
	}
	last = why;
	if (why != NULL) {
		lck_mtx_lock(&gnss_lock);
		gnss.open = false;
		lck_mtx_unlock(&gnss_lock);
		return ENXIO;
	}
	return 0;
}

static int
gnss_close(dev_t dev __unused, int flags __unused, int type __unused, proc_t p __unused)
{
	lck_mtx_lock(&gnss_lock);
	gnss.stop = true;
	wakeup(&gnss.message_n);
	while (gnss.running) {
		(void)msleep(&gnss.running, &gnss_lock, PWAIT, GNSS_NODE, NULL);
	}
	say("lga_gnss: closed: %llu bytes from the chip, %llu to it, %llu lost, %u messages it did not answer\n",
	    (unsigned long long)gnss.in, (unsigned long long)gnss.out, (unsigned long long)gnss.lost, gnss.silent);
	bzero(gnss.ring, sizeof(gnss.ring));    /* it held positions */
	gnss.open = false;
	lck_mtx_unlock(&gnss_lock);
	return 0;
}

static int
gnss_read(dev_t dev __unused, struct uio *uio, int ioflag)
{
	uint8_t piece[512];
	int error = 0;

	lck_mtx_lock(&gnss_lock);
	while (error == 0 && gnss.head == gnss.tail) {
		error = (ioflag & IO_NDELAY) ? EWOULDBLOCK : msleep(&gnss.head, &gnss_lock, PZERO | PCATCH, GNSS_NODE, NULL);
	}
	while (error == 0 && gnss.head != gnss.tail && uio_resid(uio) > 0) {
		uint32_t n = 0;
		while (n < sizeof(piece) && gnss.head != gnss.tail && (user_ssize_t)n < uio_resid(uio)) {
			piece[n++] = gnss.ring[gnss.tail++ % RING];
		}
		lck_mtx_unlock(&gnss_lock);
		error = uiomove((caddr_t)piece, (int)n, uio);
		lck_mtx_lock(&gnss_lock);
	}
	lck_mtx_unlock(&gnss_lock);
	return error;
}

static int
gnss_write(dev_t dev __unused, struct uio *uio, int ioflag __unused)
{
	user_ssize_t n = uio_resid(uio);
	int error;

	if (n < 1 || n > (user_ssize_t)KEPLER_SEND_MAX) {
		return EINVAL;
	}
	lck_mtx_lock(&gnss_lock);
	if (gnss.writing) {
		lck_mtx_unlock(&gnss_lock);
		return EBUSY;
	}
	gnss.writing = true;
	lck_mtx_unlock(&gnss_lock);
	error = uiomove((caddr_t)gnss.message, (int)n, uio);
	lck_mtx_lock(&gnss_lock);
	if (error == 0) {
		gnss.message_n = (uint32_t)n;
		wakeup(&gnss.message_n);
		while (gnss.message_n != 0) {   /* 5 s at the most, and the thread always answers */
			(void)msleep(&gnss.answer, &gnss_lock, PWAIT, GNSS_NODE, NULL);
		}
		error = gnss.answer;
	}
	gnss.writing = false;
	lck_mtx_unlock(&gnss_lock);
	return error;
}

static const struct cdevsw gnss_cdevsw = {
	.d_open = gnss_open, .d_close = gnss_close, .d_read = gnss_read, .d_write = gnss_write,
	.d_ioctl = eno_ioctl, .d_stop = eno_stop, .d_reset = eno_reset, .d_select = eno_select,
	.d_mmap = eno_mmap, .d_strategy = eno_strat, .d_type = 0
};

/* ---- the start --------------------------------------------------------------------------------------------------- */

/* the phone's line is in LSIO_E, whose registers are only there with power: not read, only its power is asked */
static void
look_once(void)
{
	struct lga_pad_state s;
	uint32_t state = 0;
	(void)supplies_ok();
	const char *why = hakios_lga_gpio_read(LGA_GPIO_CPM, CHIP_LINE_PAD, &s);
	if (why != NULL) {
		say("lga_gnss: the chip's line: %s\n", why);
	} else {
		say("lga_gnss: the chip's line (cpm pad %x): function %x, pull %u, %s\n", CHIP_LINE_PAD, s.function, s.pull,
		    s.level ? "high" : "low");
	}
	why = hakios_lga_cpm_power_get(CPM_SS_LSIO_E, &state);
	if (why != NULL) {
		say("lga_gnss: the phone's line's subsystem: %s\n", why);
	} else {
		say("lga_gnss: the phone's line's subsystem is in state %u. Nothing switched\n", state);
	}
}

static void
start(thread_call_param_t p0 __unused, thread_call_param_t p1 __unused)
{
	if (mode == MODE_LOOK) {
		look_once();
		return;
	}
	int major = cdevsw_add(-1, &gnss_cdevsw);
	if (major < 0 || devfs_make_node(makedev(major, 0), DEVFS_CHAR, UID_ROOT, GID_WHEEL, 0600, GNSS_NODE) == NULL) {
		say("lga_gnss: /dev/" GNSS_NODE " cannot be made\n");
		return;
	}
	say("lga_gnss: /dev/" GNSS_NODE " made; nothing touched until it is opened\n");
}

__startup_func
static void
lga_gnss_init(void)
{
	uint64_t deadline;
	if (!PE_parse_boot_argn("lga_gnss", &mode, sizeof(mode))) {
		mode = MODE_DEVICE;
	}
	if (mode == MODE_OFF || mode >= MODES) {
		return;
	}
	start_call = thread_call_allocate(start, NULL);
	if (start_call == NULL) {
		say("lga_gnss: no call to start from\n");
		return;
	}
	clock_interval_to_deadline(START_WAIT_MS, NSEC_PER_MSEC, &deadline);
	thread_call_enter_delayed(start_call, deadline);
}
STARTUP(EARLY_BOOT, STARTUP_RANK_LAST, lga_gnss_init);
