/* SPDX-License-Identifier: MIT-0 */
/*
 * What a phone's sensor driver hands its samples to (hakios.sensor_feed.h): the tap of the kernel's own consumer, and
 * /dev/hakios-sensors with its queue, its readers, the rates programs ask for and the lines they write to the log.
 * Taken out of the Galaxy S9's sensor hub driver, for every phone; tools/sensor-feed-test.sh compares what comes out for
 * the S9 with a recording made of that driver before.
 */
#include <kern/locks.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <sys/conf.h>
#include <sys/errno.h>
#include <sys/hakios.log.h>
#include <sys/hakios.sensors.h>
#include <sys/hakios.xnu.h>
#include <sys/param.h>
#include <sys/proc.h>
#include <sys/systm.h>
#include <sys/uio.h>
#include <miscfs/devfs/devfs.h>
#include "hakios.dev_strict.h"
#include "hakios.sensor_feed.h"
#include "hakios.sensor_queue.h"

#define RATE_MS_LEAST           5
#define RATE_MS_MOST            1000

static LCK_GRP_DECLARE(feed_group, "hakios.sensor_feed");
static LCK_MTX_DECLARE(feed_lock, &feed_group);         /* the queue and who reads it */
static struct sensor_queue queue;
static bool waiting;                                    /* a reader sleeps on &queue */
static bool open_now;                                   /* a program has the device open */
static const struct hakios_sensor_source *source;       /* set before the device is there, and never again */

/*
 * A consumer inside the kernel: `tap` is called on the source's thread with every sample that is also queued for
 * /dev/hakios-sensors, readers or not. One consumer; the ios-27 tree's HID services take the samples this way (the
 * fork's iokit/Kernel/arm/hid/SweetHIDSensors.cpp, boot-arg shub_hid=N). It must not block. The name is the one the fork
 * calls, from when the S9's sensor hub (SSP) was the only source.
 */
void hakios_ssp_tap(void (*tap)(const struct hakios_sensor_sample *));
static void (*volatile sample_tap)(const struct hakios_sensor_sample *);

void
hakios_ssp_tap(void (*tap)(const struct hakios_sensor_sample *))
{
	sample_tap = tap;
}

void
hakios_sensor_feed_post(const struct hakios_sensor_sample *sample)
{
	void (*tap)(const struct hakios_sensor_sample *) = sample_tap;

	if (tap != NULL) {
		tap(sample);
	}
	lck_mtx_lock(&feed_lock);
	if (open_now) {
		sensor_queue_put(&queue, sample);
		if (waiting) {
			waiting = false;
			wakeup(&queue);
		}
	}
	lck_mtx_unlock(&feed_lock);
}

uint32_t
hakios_sensor_feed_lost(void)
{
	return queue.lost;
}

bool
hakios_sensor_feed_tapped(void)
{
	return sample_tap != NULL;
}

bool
hakios_sensor_feed_open(void)
{
	return open_now;
}

static int
sensors_open(__unused dev_t dev, __unused int flags, __unused int devtype, __unused proc_t p)
{
	/*
	 * hakios_dev_strict=1 (drivers/core/hakios.platform.c): opened only by root and by backboardd (the screen's
	 * rotation: o.dylib)
	 */
	static const char *const programs[] = { "/usr/libexec/backboardd", NULL };

	if (hakios_dev_open_check("/dev/hakios-sensors", programs) != 0) {
		return EPERM;
	}
	lck_mtx_lock(&feed_lock);
	open_now = true;
	sensor_queue_clear(&queue);
	lck_mtx_unlock(&feed_lock);
	return 0;
}

/* a character device's close is called once, when the last of its opens goes (spec_close()), however many there were */
static int
sensors_close(__unused dev_t dev, __unused int flags, __unused int devtype, __unused proc_t p)
{
	lck_mtx_lock(&feed_lock);
	open_now = false;
	source->rates_over();
	lck_mtx_unlock(&feed_lock);
	return 0;
}

static int
sensors_read(__unused dev_t dev, struct uio *uio, __unused int ioflag)
{
	int error = 0;

	lck_mtx_lock(&feed_lock);
	while (sensor_queue_empty(&queue)) {
		waiting = true;
		error = msleep(&queue, &feed_lock, PZERO | PCATCH, HAKIOS_SENSORS_NAME, NULL);
		if (error != 0) {
			lck_mtx_unlock(&feed_lock);
			return error;
		}
	}
	while (!sensor_queue_empty(&queue) && uio_resid(uio) >= (user_ssize_t)sizeof(struct hakios_sensor_sample)) {
		struct hakios_sensor_sample o = sensor_queue_take(&queue);

		lck_mtx_unlock(&feed_lock);
		error = uiomove((caddr_t)&o, sizeof(o), uio);
		lck_mtx_lock(&feed_lock);
		if (error != 0) {
			break;
		}
	}
	lck_mtx_unlock(&feed_lock);
	return error;
}

static bool
is_sensor(uint32_t type)
{
	return type >= HAKIOS_SENSOR_ACCEL && type <= HAKIOS_SENSOR_PROXIMITY;
}

/*
 * The records of a write(), the first of which is in *r already: the period a sensor is to be read at from now on. One of
 * no sensor or of a period outside 5 to 1000 ms (other than off and the boot's) fails the write; those before it stand.
 */
static int
take_rates(struct hakios_sensor_rate *r, struct uio *uio)
{
	for (;;) {
		int error;

		if (!is_sensor(r->type) || (r->period_ms != HAKIOS_SENSOR_RATE_OFF && r->period_ms != HAKIOS_SENSOR_RATE_BOOT &&
		    (r->period_ms < RATE_MS_LEAST || r->period_ms > RATE_MS_MOST))) {
			return EINVAL;
		}
		source->rate(r->type, r->period_ms);
		if (uio_resid(uio) < (user_ssize_t)sizeof(*r)) {
			return 0;
		}
		error = uiomove((caddr_t)r, sizeof(*r), uio);
		if (error != 0) {
			return error;
		}
	}
}

/* `n` characters of a program's, into the log with its name: no line's end, and nothing that is not a character */
static void
say_text(char *text, size_t n)
{
	char name[32] = "?";

	while (n > 0 && (text[n - 1] == '\n' || text[n - 1] == '\r')) {
		n--;
	}
	text[n] = 0;
	for (size_t i = 0; i < n; i++) {
		if (text[i] < 0x20 || text[i] > 0x7e) {
			text[i] = '.';
		}
	}
	proc_selfname(name, (int)sizeof(name));
	say("sensors: %s[%d] says: %s\n", name, proc_selfpid(), text);
}

/*
 * write() takes two things, told apart by their first bytes:
 *  - struct hakios_sensor_rate records (userland/src/inject.c on iOS 16.5): a whole number of them, the first one's
 *    type a HAKIOS_SENSOR_* (1-6) as a little-endian word, so its second to fourth bytes are zero;
 *  - a line of text (tools/ios27/sensors/orientation.c on iOS 27), which goes to the kernel's log with the writer's
 *    name: what the reader in user space has to say (it found the device, which orientation it worked out) is then
 *    on the USB console beside the driver's own lines, on systems whose user space has no other way there. At most 200
 *    characters a write. Text has no zero byte, so no line is taken for a record.
 */
static int
sensors_write(__unused dev_t dev, struct uio *uio, __unused int ioflag)
{
	char text[201];
	size_t n = (size_t)uio_resid(uio), have = 0;
	int error;

	if (n >= sizeof(struct hakios_sensor_rate) && n % sizeof(struct hakios_sensor_rate) == 0) {
		struct hakios_sensor_rate r;

		error = uiomove((caddr_t)&r, sizeof(r), uio);
		if (error != 0) {
			return error;
		}
		if (is_sensor(r.type)) {
			return take_rates(&r, uio);
		}
		/* not a record: the first bytes are a line of text's */
		memcpy(text, &r, sizeof(r));
		have = sizeof(r);
	}
	if (n > sizeof(text) - 1) {
		n = sizeof(text) - 1;
	}
	error = uiomove(text + have, (int)(n - have), uio);
	if (error != 0) {
		return error;
	}
	uio_setresid(uio, 0);           /* the rest of a longer write is dropped, not an error */
	say_text(text, n);
	return 0;
}

static const struct cdevsw sensors_cdevsw = {
	.d_open = sensors_open,
	.d_close = sensors_close,
	.d_read = sensors_read,
	.d_write = sensors_write,
	.d_ioctl = eno_ioctl,
	.d_stop = eno_stop,
	.d_reset = eno_reset,
	.d_select = eno_select,
	.d_mmap = eno_mmap,
	.d_strategy = eno_strat,
	.d_type = 0,
};

void
hakios_sensor_feed_make_device(const struct hakios_sensor_source *from)
{
	source = from;
	int major = cdevsw_add(-1, &sensors_cdevsw);

	if (major < 0 || devfs_make_node(makedev(major, 0), DEVFS_CHAR, UID_ROOT, GID_WHEEL, 0666,
	    HAKIOS_SENSORS_NAME) == NULL) {
		say("%s: /dev/%s could not be made\n", from->who, HAKIOS_SENSORS_NAME);
		return;
	}
	say("%s: /dev/%s made\n", from->who, HAKIOS_SENSORS_NAME);
}
