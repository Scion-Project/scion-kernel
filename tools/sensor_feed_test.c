/* SPDX-License-Identifier: MIT-0 */
/*
 * The Galaxy S9's samples on their way to iOS, on a computer (tools/sensor-feed-test.sh): the driver's own files that
 * take a sample from the hub's bytes to the kernel's consumer and to /dev/hakios-sensors, run through what the hub sends
 * and what programs do with the device. Everything that comes out is printed: the script compares it with
 * tools/sensor-feed/s9.txt, printed by the same test around the files as they were before the way was shared with other
 * phones. Any difference is a change of the S9's behaviour.
 */
#include <stdarg.h>
#include "sensor_feed_kernel.h"
#include "hakios.sensors.h"
#include "hakios.ssp_internal.h"

void hakios_ssp_tap(void (*tap)(const struct hakios_sensor_sample *));
/* tools/sensor-feed-test.sh puts these into hakios.ssp_dev.c */
void test_selfread(uint32_t seconds);
uint32_t test_lost(void);

/* ---- the kernel ---- */
uint64_t test_now_ns = 1000000000ull;
static const struct cdevsw *dev;
static int refuse_open, wakes, node_fails;

int
say(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	int n = vprintf(fmt, ap);
	va_end(ap);
	return n;
}

int
uiomove(caddr_t at, int n, struct uio *u)
{
	if (n > u->left) {
		n = (int)u->left;
	}
	if (u->at == NULL) {
		return EFAULT;
	}
	memcpy(u->to_program ? (void *)u->at : (void *)at, u->to_program ? (void *)at : (void *)u->at, (size_t)n);
	u->at += n;
	u->left -= n;
	return 0;
}

int
msleep(void *on __unused, lck_mtx_t *lock, int priority, const char *why, void *deadline __unused)
{
	printf("  a reader sleeps: lock held %d, priority %x, \"%s\"\n", lock->held, priority, why);
	return EINTR;
}

void wakeup(void *on __unused) { wakes++; }
int cdevsw_add(int at __unused, const struct cdevsw *sw) { dev = sw; return node_fails == 1 ? -1 : 9; }

void *
devfs_make_node(dev_t d, int kind, int uid, int gid, int mode, const char *name)
{
	printf("  node: device %x kind %d uid %d gid %d mode %o \"%s\"\n", (unsigned)d, kind, uid, gid, (unsigned)mode, name);
	return node_fails == 2 ? NULL : (void *)&dev;
}

void proc_selfname(char *to, int cap) { snprintf(to, (size_t)cap, "backboardd"); }
int proc_selfpid(void) { return 42; }

int
hakios_dev_open_check(const char *path, const char *const *programs)
{
	printf("  may it open %s? also %s\n", path, programs[0]);
	return refuse_open;
}

/* ---- the rest of the S9's driver ---- */
struct ssp_state ssp;
uint32_t period_ms = 20, want_sensors = 0xffffffff;
bool acc_cal_subtract;
int32_t acc_cal[3] = { 11, -22, 33 };
void text_rpc(const char *what, const uint8_t *d, uint16_t n) { printf("  text %s %02x %u\n", what, d[0], n); }
static int refuse_cmd;

bool
ssp_cmd(uint8_t cmd, uint16_t type, uint32_t arg, uint8_t *buf, uint16_t len)
{
	printf("  hub: command %x type %x arg %x:", cmd, type, arg);
	for (int i = 0; i < len; i++) {
		printf(" %02x", buf[i]);
	}
	printf("\n");
	return cmd != refuse_cmd;
}

bool
sensor_on(uint8_t id, uint32_t ms)
{
	printf("  hub: sensor %u on, %u ms\n", id, ms);
	ssp.enabled |= 1ull << id;
	return true;
}

/* ---- what is looked at ---- */
static void
show(const char *who, const struct hakios_sensor_sample *s)
{
	printf("  %s: type %u scale %d at %llu hub %llu: %d %d %d %d\n", who, s->type, s->scale, (unsigned long long)s->time,
	    (unsigned long long)s->hub_ns, s->v[0], s->v[1], s->v[2], s->v[3]);
}

static void tap(const struct hakios_sensor_sample *s) { show("tap", s); }

static void
hub_sends(uint8_t id, uint8_t size, uint32_t seed)
{
	struct shub_sample s;
	uint8_t bytes[24];
	for (unsigned i = 0; i < sizeof(bytes); i++) {
		seed = seed * 1103515245u + 12345u;
		bytes[i] = (uint8_t)(seed >> 16);
	}
	memset(&s, 0, sizeof(s));
	s.sensor = id;
	s.size = size;
	s.time = test_now_ns - 5000000ull;
	s.data = bytes;
	on_sample(NULL, &s);
}

static void
program_reads(unsigned samples, int short_by)
{
	struct hakios_sensor_sample got[300];
	size_t bytes = samples * sizeof(got[0]) - (size_t)short_by;
	struct uio u = { (uint8_t *)got, (user_ssize_t)bytes, true };
	int error = dev->d_read(0, &u, 0);
	unsigned n = (unsigned)((bytes - (size_t)u.left) / sizeof(got[0]));
	printf("read of %u less %d: error %d, %u samples, %ld left\n", samples, short_by, error, n, (long)u.left);
	for (unsigned i = 0; i < n; i++) {
		if (i < 3 || i + 2 > n) {
			show("read", &got[i]);
		}
	}
}

static void
program_writes(const void *bytes, size_t n)
{
	uint8_t copy[600];
	memcpy(copy, bytes, n);
	struct uio u = { copy, (user_ssize_t)n, false };
	int error = dev->d_write(0, &u, 0);
	printf("write of %zu: error %d, %ld left; to carry out %llx\n", n, error, (long)u.left, (unsigned long long)rate_pending);
}

static void
rates(const char *what)
{
	printf("%s: to carry out %llx, made %d:", what, (unsigned long long)rate_pending, rates_made);
	for (unsigned i = 0; i < SSP_SENSORS; i++) {
		printf(" %x", rate_ms[i]);
	}
	printf("\n");
}

/* the S9's reader inside the kernel: the same open, read and close; the hub sends while it waits, once
 * more than the queue holds */
void delay_for_interval(uint32_t n, uint64_t unit) { test_now_ns += n * unit; }
static unsigned selfread_asks;
int
vnode_open(const char *path, int flags, int mode, int link, vnode_t *vp, vfs_context_t c)
{
	printf("  vnode_open %s %d %d %d %d\n", path, flags, mode, link, c);
	*vp = NULL;
	return dev->d_open(0, 0, 0, NULL);
}
int vnode_close(vnode_t vp __unused, int flags __unused, vfs_context_t c __unused) { return dev->d_close(0, 0, 0, NULL); }
int
vn_rdwr(int rw __unused, vnode_t vp __unused, caddr_t at, int n, off_t from __unused, int seg __unused, int flags __unused,
    kauth_cred_t cred __unused, int *left, proc_t p __unused)
{
	struct uio u = { (uint8_t *)at, n, true };
	for (unsigned i = 0; i < (selfread_asks == 9 ? 300 : 1 + selfread_asks % 20); i++) {
		test_now_ns += selfread_asks == 9 ? 1000000ull : 20000000ull;
		hub_sends(i % 2 ? SSP_GYRO : SSP_ACCEL, i % 2 ? 12 : 6, selfread_asks * 7 + i);
	}
	if (selfread_asks++ == 30) {
		return EIO;
	}
	int error = dev->d_read(0, &u, 0);
	*left = (int)u.left;
	return error;
}

int
main(void)
{
	static const struct { uint8_t id, size; } sensors[] = { { SSP_ACCEL, 6 }, { SSP_GYRO, 12 }, { SSP_MAG, 14 }, { SSP_PRESSURE, 10 },
		{ SSP_LIGHT, 20 }, { SSP_PROXIMITY, 6 } };
	const unsigned kinds = sizeof(sensors) / sizeof(sensors[0]);

	node_fails = 1;
	make_device();
	node_fails = 2;
	make_device();
	node_fails = 0;
	make_device();
	rates("at the start");

	printf("-- nobody listens\n");
	hub_sends(SSP_ACCEL, 6, 1);
	printf("-- the kernel's own consumer\n");
	hakios_ssp_tap(tap);
	for (unsigned r = 0; r < 12; r++) {
		test_now_ns += 20000000ull;
		ssp.accel_range = r % 3 == 0 ? 0 : (uint8_t)(r % 3 * 4);
		acc_cal_subtract = r >= 6;
		hub_sends(sensors[r % kinds].id, sensors[r % kinds].size, r + 100);
	}
	hub_sends(15, 8, 9);                    /* one that goes nowhere */
	fake_v[0] = 1; fake_v[1] = 2; fake_v[2] = -4096;
	fake_until_ns = test_now_ns + 1;
	hub_sends(SSP_ACCEL, 6, 77);
	test_now_ns += 2;
	hub_sends(SSP_ACCEL, 6, 77);

	printf("-- a program\n");
	refuse_open = 1;
	printf("open refused: %d\n", dev->d_open(0, 0, 0, NULL));
	refuse_open = 0;
	printf("open: %d\n", dev->d_open(0, 0, 0, NULL));
	program_reads(4, 0);                    /* nothing there: what came before it opened is not its */
	hakios_ssp_tap(NULL);
	printf("woken %d\n", wakes);
	for (unsigned r = 0; r < 7; r++) {
		test_now_ns += 20000000ull;
		hub_sends(sensors[r % kinds].id, sensors[r % kinds].size, r + 200);
	}
	printf("woken %d\n", wakes);
	program_reads(3, 1);
	program_reads(3, 0);
	program_reads(10, 0);
	program_reads(10, 0);
	struct uio nowhere = { NULL, 400, true };
	hub_sends(SSP_ACCEL, 6, 5);
	printf("read to nowhere: %d\n", dev->d_read(0, &nowhere, 0));
	for (unsigned r = 0; r < 300; r++) {
		test_now_ns += 5000000ull;
		hub_sends(SSP_GYRO, 12, r + 1000);
	}
	program_reads(300, 0);

	printf("-- its rates\n");
	struct hakios_sensor_rate rate[8] = { { HAKIOS_SENSOR_ACCEL, 100 }, { HAKIOS_SENSOR_GYRO, HAKIOS_SENSOR_RATE_OFF },
		{ HAKIOS_SENSOR_MAG, 5 }, { HAKIOS_SENSOR_PRESSURE, 1000 }, { HAKIOS_SENSOR_LIGHT, HAKIOS_SENSOR_RATE_BOOT },
		{ HAKIOS_SENSOR_PROXIMITY, 250 } };
	program_writes(rate, 2 * sizeof(rate[0]));
	rates("after two");
	program_writes(rate, 6 * sizeof(rate[0]));
	rates("after six");
	program_writes(rate, 6 * sizeof(rate[0]));
	ssp.found = ~0ull & ~(1ull << SSP_MAG);
	ssp.enabled = 1ull << SSP_ACCEL | 1ull << SSP_GYRO;
	apply_rates();
	rates("carried out");
	apply_rates();
	static const struct hakios_sensor_rate bad[] = { { HAKIOS_SENSOR_ACCEL, 4 }, { HAKIOS_SENSOR_ACCEL, 1001 }, { 7, 100 }, { 0, 100 },
		{ HAKIOS_SENSOR_PROXIMITY, 1 } };
	for (unsigned i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
		program_writes(&bad[i], sizeof(bad[i]));
		struct hakios_sensor_rate two[3] = { { HAKIOS_SENSOR_ACCEL, 40 + i }, bad[i], { HAKIOS_SENSOR_GYRO, 60 } };
		program_writes(two, sizeof(two));
	}
	refuse_cmd = SSP_CHANGE_DELAY;
	apply_rates();
	refuse_cmd = 0;
	rates("after bad ones");
	program_writes(rate, 7);
	program_writes(rate, 0);

	printf("-- its text\n");
	program_writes("orientation 6\r\n", 15);
	program_writes("eight ch", 8);
	program_writes("sixteen letters!", 16);
	program_writes("tab\there \x80 \x7f", 12);
	char line[600];
	for (unsigned i = 0; i < sizeof(line); i++) {
		line[i] = (char)('a' + i % 26);
	}
	program_writes(line, 200);
	program_writes(line, 201);
	program_writes(line, 199);
	program_writes(line, 592);

	printf("-- it closes\n");
	hub_sends(SSP_ACCEL, 6, 5);
	printf("close: %d\n", dev->d_close(0, 0, 0, NULL));
	rates("closed");
	apply_rates();
	hub_sends(SSP_ACCEL, 6, 6);
	printf("open: %d\n", dev->d_open(0, 0, 0, NULL));
	program_reads(4, 0);
	printf("close: %d\n", dev->d_close(0, 0, 0, NULL));
	tally_say(5);
	for (uint8_t id = 0; id < SSP_SENSORS; id++) {
		printf(" %u", boot_ms(id));
	}
	printf("\n-- nobody listens for a long time\n");
	uint32_t lost = test_lost();
	for (unsigned r = 0; r < 300; r++) {
		hub_sends(SSP_GYRO, 12, r);
	}
	printf("lost %u, and %u more of a reader that is not there\n", lost, test_lost() - lost);
	printf("-- read from inside the kernel\n");
	test_selfread(3);
	refuse_open = 1;
	test_selfread(3);
	return 0;
}
