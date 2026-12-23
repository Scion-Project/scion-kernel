#define HAKIOS_SOC_FIXED
/*
 * hakios.ssp_dev.c: the hub behind /dev/hakios-sensors (hakios.sensor_feed.c has the device itself): the rates user space
 * asks for and their carrying out, and shub_selfread's reader inside the kernel.
 * Part of the sensor hub's driver; hakios.ssp.c's head comment says what it does and why.
 */
#include <kern/clock.h>
#include <kern/locks.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <mach/mach_time.h>
#include <mach/mach_types.h>
#include <pexpert/pexpert.h>
#include <sys/conf.h>
#include <sys/param.h>
#include <sys/errno.h>
#include <sys/hakios.exynos_acpm.h>
#include <sys/hakios.exynos_spi.h>
#include <sys/hakios.input.h>
#include <sys/hakios.sensors.h>
#include <sys/proc.h>
#include <sys/sysctl.h>
#include <sys/systm.h>
#include <sys/uio.h>
#include <sys/vnode.h>          /* IO_NDELAY */
#include <sys/fcntl.h>
#include <miscfs/devfs/devfs.h>
#include <sys/hakios.exynos_soc.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include "hakios.exynos_gpio.h"
#include "hakios.ssp_internal.h"

/*
 * The rate each sensor is read at, as user space asks for it (a write() to the device): what iOS's clients want, so that the hub does not stream the accelerometer, the gyroscope and the magnetometer at 50 Hz to a backboardd
 * that throws the samples away (backboardd used 12% of a core with the screen off doing that).
 * RATE_BOOT is the boot's rate (shub_ms, or 200 ms for light, proximity and pressure); 0 is off. run() carries the
 * changes out between its reads (apply_rates()); the last close puts every sensor back to the boot's rate, so a
 * reader that dies leaves nothing switched off.
 */
uint32_t rate_ms[SSP_SENSORS];                  /* 0 = off, HAKIOS_SENSOR_RATE_BOOT = the boot's; under shub_lock */
volatile uint64_t rate_pending;                 /* the sensors whose rate_ms run() has still to carry out */
bool rates_made;

/* Samsung's number of the sensor behind a HAKIOS_SENSOR_* type; -1 if none */
static int
ssp_id_of(uint32_t type)
{
	switch (type) {
	case HAKIOS_SENSOR_ACCEL: return SSP_ACCEL;
	case HAKIOS_SENSOR_GYRO: return SSP_GYRO;
	case HAKIOS_SENSOR_MAG: return SSP_MAG;
	case HAKIOS_SENSOR_PRESSURE: return SSP_PRESSURE;
	case HAKIOS_SENSOR_LIGHT: return SSP_LIGHT;
	case HAKIOS_SENSOR_PROXIMITY: return SSP_PROXIMITY;
	default: return -1;
	}
}

/* every sensor back to the boot's rate (called with shub_lock held) */
static void
rates_to_boot_locked(void)
{
	for (uint32_t id = 0; id < SSP_SENSORS; id++) {
		if (rates_made && rate_ms[id] != HAKIOS_SENSOR_RATE_BOOT) {
			rate_pending |= 1ull << id;
		}
		rate_ms[id] = HAKIOS_SENSOR_RATE_BOOT;
	}
	rates_made = true;
}

/* the rate user space wants a sensor at; the type and the period were looked at before */
static void
sensors_rate(uint32_t type, uint32_t ms)
{
	int id = ssp_id_of(type);

	if (id < 0) {
		return;
	}
	lck_mtx_lock(&shub_lock);
	if (!rates_made) {
		rates_to_boot_locked();
	}
	if (rate_ms[id] != ms) {
		rate_ms[id] = ms;
		rate_pending |= 1ull << id;
	}
	lck_mtx_unlock(&shub_lock);
}

/* the last reader closed the device */
static void
sensors_rates_over(void)
{
	lck_mtx_lock(&shub_lock);
	if (rates_made) {
		rates_to_boot_locked();
	}
	lck_mtx_unlock(&shub_lock);
}

void
make_device(void)
{
	static const struct hakios_sensor_source hub = { "shub", sensors_rate, sensors_rates_over };

	hakios_sensor_feed_make_device(&hub);
}

/*
 * ---- shub_selfread=N: the device read from inside the kernel, as a program would read it ----
 *
 * /dev/hakios-sensors opened by its path and read through VFS (vnode_open, vn_rdwr into kernel memory, vnode_close):
 * the same open(), read() and close() as a process's. For a kernel whose user space has no reader yet,
 * and to see that the queue hands every sample over at the hub's rate.
 */
static int selfread_ask;        /* seconds asked for (the boot-arg's, then the sysctl's) */
SYSCTL_DECL(_kern_hakios);
SYSCTL_INT(_kern_hakios, OID_AUTO, sensors_selfread, CTLFLAG_RW | CTLFLAG_KERN | CTLFLAG_LOCKED, &selfread_ask, 0,
    "set to N in a run with shub_selfread=: /dev/hakios-sensors read for N seconds from inside the kernel (hakios.ssp.c)");

static void
selfread_run(uint32_t seconds)
{
	static const char *const names[] = { "", "accelerometer", "gyroscope", "magnetometer", "barometer", "light",
		                             "proximity" };
	struct { uint64_t n, last_hub, longest_ns, last_mach, backwards; struct hakios_sensor_sample last; } per[7];
	struct hakios_sensor_sample buf[16];
	vfs_context_t ctx = vfs_context_kernel();
	uint64_t start = now_ns(), end = start + (uint64_t)seconds * NSEC_PER_SEC, total = 0, reads = 0, ms, most = 0;
	uint32_t lost0;
	vnode_t vp = NULLVP;
	int error;

	memset(per, 0, sizeof(per));
	error = vnode_open(HAKIOS_SENSORS_DEVICE, FREAD, 0, 0, &vp, ctx);
	if (error != 0) {
		say("shub: selfread: %s cannot be opened (%d)\n", HAKIOS_SENSORS_DEVICE, error);
		return;
	}
	lost0 = hakios_sensor_feed_lost();
	say("shub: selfread: %s opened from inside the kernel; reading for %u s, %zu bytes a sample\n", HAKIOS_SENSORS_DEVICE,
	    seconds, sizeof(buf[0]));
	while (now_ns() < end) {
		int resid = (int)sizeof(buf), got;

		error = vn_rdwr(UIO_READ, vp, (caddr_t)buf, (int)sizeof(buf), 0, UIO_SYSSPACE, 0, vfs_context_ucred(ctx), &resid,
		    vfs_context_proc(ctx));
		if (error != 0) {
			say("shub: selfread: read failed (%d) after %llu samples\n", error, total);
			break;
		}
		got = (int)(sizeof(buf) - (size_t)resid) / (int)sizeof(buf[0]);
		reads++;
		if ((uint64_t)got > most) {
			most = (uint64_t)got;
		}
		for (int i = 0; i < got; i++) {
			const struct hakios_sensor_sample *o = &buf[i];
			uint32_t t = o->type < 7 ? o->type : 0;

			if (per[t].n != 0 && o->hub_ns > per[t].last_hub && o->hub_ns - per[t].last_hub > per[t].longest_ns) {
				per[t].longest_ns = o->hub_ns - per[t].last_hub;
			}
			per[t].backwards += per[t].n != 0 && (o->hub_ns <= per[t].last_hub || o->time < per[t].last_mach);
			per[t].last_hub = o->hub_ns;
			per[t].last_mach = o->time;
			per[t].last = *o;
			per[t].n++;
			total++;
		}
	}
	ms = (now_ns() - start) / NSEC_PER_MSEC;
	(void)vnode_close(vp, FREAD, ctx);
	say("shub: selfread: %llu SAMPLES READ THROUGH %s in %llu ms, %llu reads (at most %llu samples in one), %u lost in the "
	    "queue, %llu of a type the header does not name\n", total, HAKIOS_SENSORS_DEVICE, ms, reads, most, hakios_sensor_feed_lost() - lost0,
	    per[0].n);
	for (uint32_t t = 1; t < 7; t++) {
		uint64_t tenths = ms ? per[t].n * 10000 / ms : 0;

		if (per[t].n == 0) {
			continue;
		}
		say("shub: selfread: %-13s %llu samples, %llu.%llu a second, the longest step between two %llu ms by the hub's "
		    "clock, %llu out of order; the last: %d %d %d %d (scale %d)\n", names[t], per[t].n, tenths / 10, tenths % 10,
		    per[t].longest_ns / NSEC_PER_MSEC, per[t].backwards, per[t].last.v[0], per[t].last.v[1], per[t].last.v[2],
		    per[t].last.v[3], per[t].last.scale);
	}
}

void
selfread_thread(void *arg, __unused wait_result_t result)
{
	sleep_ms(30000);                /* the root and /dev are there by then */
	__atomic_store_n(&selfread_ask, (int)(uintptr_t)arg, __ATOMIC_RELEASE);
	for (;;) {
		int n = __atomic_exchange_n(&selfread_ask, 0, __ATOMIC_ACQ_REL);

		if (n > 0) {
			selfread_run(n > 3600 ? 3600 : (uint32_t)n);
		}
		sleep_ms(500);
	}
}

/* the rate a sensor is switched on at: shub_ms, but 200 ms for light, proximity and pressure */
uint32_t
boot_ms(uint8_t id)
{
	return id == SSP_LIGHT || id == SSP_PROXIMITY || id == SSP_PRESSURE ? 200 : period_ms;
}

/*
 * Carry out the rates user space asked for (sensors_rate()): off is the hub's SENSOR_REMOVE, a new period of a sensor
 * that is on its CHANGE_DELAY (as Samsung's driver does; REMOVE and ADD if the hub does not take it), on is ADD. Only
 * the sensors switched on at the start (shub_sensors and found) are touched.
 */
void
apply_rates(void)
{
	uint64_t pending;
	uint32_t want[SSP_SENSORS];

	lck_mtx_lock(&shub_lock);
	pending = rate_pending;
	rate_pending = 0;
	memcpy(want, rate_ms, sizeof(want));
	lck_mtx_unlock(&shub_lock);
	for (uint8_t id = 0; pending != 0 && id < SSP_SENSORS; id++) {
		uint32_t ms;
		uint8_t b[10] = { id };

		if (!(pending & (1ull << id))) {
			continue;
		}
		pending &= ~(1ull << id);
		if (id >= 32 || !(want_sensors & (1u << id)) || !(ssp.found & (1ull << id))) {
			continue;
		}
		ms = want[id] == HAKIOS_SENSOR_RATE_BOOT ? boot_ms(id) : want[id];
		if (ms == 0) {
			if ((ssp.enabled & (1ull << id)) && ssp_cmd(SSP_SENSOR_REMOVE, SSP_AP2HUB_WRITE, 0, b, 5)) {
				ssp.enabled &= ~(1ull << id);
			}
			say("shub: sensor %u off (asked by user space)%s\n", id, (ssp.enabled & (1ull << id)) ? ": NOT taken" : "");
			continue;
		}
		if (ssp.enabled & (1ull << id)) {
			shub_put32(b + 1, ms);
			if (ssp_cmd(SSP_CHANGE_DELAY, SSP_AP2HUB_WRITE, 0, b, sizeof(b))) {
				say("shub: sensor %u every %u ms (asked by user space)\n", id, ms);
				continue;
			}
			if (ssp_cmd(SSP_SENSOR_REMOVE, SSP_AP2HUB_WRITE, 0, b, 5)) {
				ssp.enabled &= ~(1ull << id);
			}
		}
		say("shub: sensor %u every %u ms (asked by user space): %s\n", id, ms, sensor_on(id, ms) ? "on" : "NOT taken");
	}
}
