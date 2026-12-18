#define HAKIOS_SOC_FIXED
/*
 * hakios.ssp_samples.c: the sensors' samples: the last of each, shub_say's tallies, the conversion to
 * sys/hakios.sensors.h's units, the HID tap, and the queue that /dev/hakios-sensors is read from.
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
#include "hakios.dev_strict.h"
#include "hakios.exynos_gpio.h"
#include "hakios.ssp_internal.h"

LCK_GRP_DECLARE(shub_lck_grp, "hakios_ssp");
LCK_MTX_DECLARE(shub_lock, &shub_lck_grp);              /* last[], the queue: hub thread and readers */

struct ssp_last last[SSP_SENSORS];

static void post_sample(const struct shub_sample *s);

/*
 * shub_say: the accelerometer's (0) and the gyroscope's (1) samples since the last line, and since the start. Under
 * shub_lock. `turn` is the gyroscope's sum of counts x ms by the hub's clock: a rotation's angle in the hub's units.
 */
static struct tally {
	int64_t sum[3];
	uint32_t n;
	uint64_t last_hub, longest_ns;  /* the longest step between two samples since the last line */
	int64_t turn[3];
	uint64_t all, late;             /* since the start: samples, and steps longer than two and a half periods */
} tally[2];
uint32_t say_s;

static void
tally_sample(const struct shub_sample *s)
{
	struct tally *t = &tally[s->sensor == SSP_GYRO];
	const uint8_t *d = s->data;
	int32_t v[3];
	uint64_t step = t->last_hub != 0 && s->time > t->last_hub ? s->time - t->last_hub : 0;

	if (s->sensor == SSP_GYRO) {
		v[0] = (int32_t)shub_le32(d);
		v[1] = (int32_t)shub_le32(d + 4);
		v[2] = (int32_t)shub_le32(d + 8);
	} else {
		v[0] = (int16_t)shub_le16(d);
		v[1] = (int16_t)shub_le16(d + 2);
		v[2] = (int16_t)shub_le16(d + 4);
	}
	for (int i = 0; i < 3; i++) {
		t->sum[i] += v[i];
		if (s->sensor == SSP_GYRO && step != 0 && step < NSEC_PER_SEC) {
			t->turn[i] += (int64_t)v[i] * (int64_t)(step / 1000) / 1000;
		}
	}
	t->n++;
	t->all++;
	if (step > t->longest_ns) {
		t->longest_ns = step;
	}
	if (step > (uint64_t)period_ms * NSEC_PER_MSEC * 5 / 2) {
		t->late++;
	}
	t->last_hub = s->time;
}

/* One line for shub_say, from the hub's thread. */
void
tally_say(uint32_t seconds)
{
	struct tally a, g;
	int32_t range = ssp.accel_range ? ssp.accel_range : 8;
	int64_t ac[3] = { 0, 0, 0 }, mm[3], gc[3] = { 0, 0, 0 };
	int big = 0;

	lck_mtx_lock(&shub_lock);
	a = tally[0];
	g = tally[1];
	for (int k = 0; k < 2; k++) {
		memset(tally[k].sum, 0, sizeof(tally[k].sum));
		tally[k].n = 0;
		tally[k].longest_ns = 0;
	}
	lck_mtx_unlock(&shub_lock);
	for (int i = 0; i < 3; i++) {
		ac[i] = a.n ? a.sum[i] / (int64_t)a.n : 0;
		gc[i] = g.n ? g.sum[i] / (int64_t)g.n : 0;
		mm[i] = ac[i] * 9807 * range / 32768;         /* 32768 counts are `range` g; 1 g = 9807 mm/s2 */
		if ((ac[i] < 0 ? -ac[i] : ac[i]) > (ac[big] < 0 ? -ac[big] : ac[big])) {
			big = i;
		}
	}
	say("shub: accelerometer: %u samples in %u s, longest step %llu ms, %llu late of %llu: mean x %lld y %lld z %lld "
	    "counts = %lld %lld %lld mm/s2 (gravity 9807), most on %c%c\n", a.n, seconds, a.longest_ns / NSEC_PER_MSEC, a.late,
	    a.all, ac[0], ac[1], ac[2], mm[0], mm[1], mm[2], ac[big] < 0 ? '-' : '+', "xyz"[big]);
	/* the gyroscope: a count is a thousandth of the chip's 35 mdps step at its 1000 dps range (the hub's own log lines
	 * give both: "Sensor_Gyro" in steps and rad/s, "SSP Gyro Send" in counts), so 28571 counts are a degree a second */
	say("shub: gyroscope: %u samples, longest step %llu ms, %llu late of %llu: mean x %lld y %lld z %lld counts = %lld "
	    "%lld %lld mdps; turned since the start x %lld y %lld z %lld mdeg\n", g.n, g.longest_ns / NSEC_PER_MSEC, g.late,
	    g.all, gc[0], gc[1], gc[2], gc[0] * 35 / 1000, gc[1] * 35 / 1000, gc[2] * 35 / 1000, g.turn[0] * 35 / 1000000,
	    g.turn[1] * 35 / 1000000, g.turn[2] * 35 / 1000000);
}

void
on_sample(void *ctx, const struct shub_sample *s)
{
	(void)ctx;
	lck_mtx_lock(&shub_lock);
	if (s->sensor == SSP_ACCEL || s->sensor == SSP_GYRO) {
		tally_sample(s);
	}
	memcpy(last[s->sensor].data, s->data, s->size);
	last[s->sensor].size = s->size;
	last[s->sensor].count++;
	last[s->sensor].hub_time = s->time;
	last[s->sensor].at_ns = now_ns();
	lck_mtx_unlock(&shub_lock);
	post_sample(s);
}

void
on_text(void *ctx, const uint8_t *p, size_t n)
{
	(void)ctx;
	text_rpc("says", p, (uint16_t)(n > 150 ? 150 : n));
}

struct hakios_sensor_sample queue[QUEUE];
uint32_t q_head, q_tail, q_lost;
bool q_waiting;
int q_readers;

/*
 * Set by the console's "sensors fake X Y Z S": for S seconds the accelerometer samples handed to user space read X, Y,
 * Z (counts, Android's axes and sign; 4096 is 1 g at the 8 g range) instead of the hub's, to try iOS's rotation on a
 * phone nobody is holding. The console's "sensors" still shows the hub's own samples.
 */
volatile int32_t fake_v[3];
volatile uint64_t fake_until_ns;

/* Convert a sample to the units of sys/hakios.sensors.h. False for sensors that are not passed to user space. */
static bool
convert(const struct shub_sample *s, struct hakios_sensor_sample *o)
{
	const uint8_t *d = s->data;

	memset(o, 0, sizeof(*o));
	o->time = mach_absolute_time();
	o->hub_ns = s->time;
	switch (s->sensor) {
	case SSP_ACCEL:
		/* Samsung's HAL: 4096 LSB per g at the 8 g range. scale is the range read in ssp_init(), 8 if not read. */
		o->type = HAKIOS_SENSOR_ACCEL;
		o->v[0] = (int16_t)shub_le16(d);
		o->v[1] = (int16_t)shub_le16(d + 2);
		o->v[2] = (int16_t)shub_le16(d + 4);
		o->scale = ssp.accel_range ? ssp.accel_range : 8;
		if (acc_cal_subtract) {
			o->v[0] -= acc_cal[0];
			o->v[1] -= acc_cal[1];
			o->v[2] -= acc_cal[2];
		}
		if (now_ns() < fake_until_ns) {
			o->v[0] = fake_v[0];
			o->v[1] = fake_v[1];
			o->v[2] = fake_v[2];
		}
		return true;
	case SSP_GYRO:
		o->type = HAKIOS_SENSOR_GYRO;
		o->v[0] = (int32_t)shub_le32(d);
		o->v[1] = (int32_t)shub_le32(d + 4);
		o->v[2] = (int32_t)shub_le32(d + 8);
		return true;
	case SSP_MAG:
		o->type = HAKIOS_SENSOR_MAG;
		o->v[0] = (int16_t)shub_le16(d);
		o->v[1] = (int16_t)shub_le16(d + 2);
		o->v[2] = (int16_t)shub_le16(d + 4);
		o->v[3] = d[6];
		return true;
	case SSP_PRESSURE:
		o->type = HAKIOS_SENSOR_PRESSURE;
		o->v[0] = (int32_t)shub_le32(d);
		o->v[1] = (int16_t)shub_le16(d + 4);
		return true;
	case SSP_LIGHT:
		o->type = HAKIOS_SENSOR_LIGHT;
		o->v[0] = (int32_t)shub_le32(d);      /* lux */
		o->v[1] = (int32_t)shub_le32(d + 4);  /* colour temperature */
		return true;
	case SSP_PROXIMITY:
		o->type = HAKIOS_SENSOR_PROXIMITY;
		o->v[0] = d[0];                         /* 1: something near */
		o->v[1] = shub_le16(d + 1);
		return true;
	default:
		return false;
	}
}

/*
 * A consumer inside the kernel: `tap` is called on the hub's thread with every sample that is also queued for
 * /dev/hakios-sensors, readers or not. One consumer; the ios-27 tree's HID services take the accelerometer and the
 * gyroscope this way (the fork's iokit/Kernel/arm/hid/SweetHIDSensors.cpp, boot-arg shub_hid=N). It must not block.
 */
void hakios_ssp_tap(void (*tap)(const struct hakios_sensor_sample *));
static void (*volatile sample_tap)(const struct hakios_sensor_sample *);

void
hakios_ssp_tap(void (*tap)(const struct hakios_sensor_sample *))
{
	sample_tap = tap;
}

static void
post_sample(const struct shub_sample *s)
{
	struct hakios_sensor_sample o;
	void (*tap)(const struct hakios_sensor_sample *) = sample_tap;

	if (!convert(s, &o)) {
		return;
	}
	if (tap != NULL) {
		tap(&o);
	}
	lck_mtx_lock(&shub_lock);
	if (q_readers > 0) {
		if (q_head - q_tail >= QUEUE) {
			q_tail++;
			q_lost++;
		}
		queue[q_head++ % QUEUE] = o;
		if (q_waiting) {
			q_waiting = false;
			wakeup(&q_head);
		}
	}
	lck_mtx_unlock(&shub_lock);
}
