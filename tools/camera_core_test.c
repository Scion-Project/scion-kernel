/* SPDX-License-Identifier: MIT-0 */
/*
 * The camera core (drivers/camera/core: the ring and /dev/hakios-camera) on the build machine, against a back end made here
 * and the kernel interface of tools/camera-seq's stub (tools/camera-core-test.sh). Frames are published while a reader
 * waits and while it copies, as hardware does.
 */
#include <stdlib.h>
#include "xnu_stub.h"
#include "hakios.camera_core.h"

#define W       16u
#define H       6u
#define LINE    64u             /* the hardware's stride: more than two bytes a pixel */
#define MS      1000000ULL
#define LINE_NS 1000000u        /* six lines of a millisecond: a frame every 6 ms */

static int failures;
#define CHECK(c) do { if (!(c)) { printf("camera_core_test:%d: %s\n", __LINE__, #c); failures++; } } while (0)

/* ---- the kernel, as much as the core uses ---- */
static uint64_t now = 1000 * MS;
static uint32_t strict, uid;
static bool copy_locked;
static void (*on_sleep)(void);
static void *last_woken;
static const struct cdevsw *dev;
static bool devfs_ok = true;

uint64_t mach_absolute_time(void) { return now; }
void nanoseconds_to_absolutetime(uint64_t ns, uint64_t *t) { *t = ns; }
boolean_t PE_parse_boot_argn(const char *n, void *p, int s) { (void)n; memcpy(p, &strict, (size_t)s); return TRUE; }
void lck_mtx_lock(lck_mtx_t *m) { CHECK(m->held == 0); m->held = 1; if (m != &hakios_camera_lock) { copy_locked = true; } }
void lck_mtx_unlock(lck_mtx_t *m) { CHECK(m->held == 1); m->held = 0; if (m != &hakios_camera_lock) { copy_locked = false; } }
int
msleep(void *chan, lck_mtx_t *m, int pri, const char *what, struct timespec *ts)
{
	(void)chan; (void)pri; (void)what;
	CHECK(m == &hakios_camera_lock && m->held == 1);
	now += (uint64_t)ts->tv_nsec;
	if (on_sleep != NULL) {
		m->held = 0;
		on_sleep();
		m->held = 1;
	}
	return EWOULDBLOCK;
}
void wakeup(void *chan) { last_woken = chan; }
int seq_enodev(void) { return ENODEV; }
int cdevsw_add(int i, const struct cdevsw *c) { (void)i; dev = c; return 7; }
void *devfs_make_node(dev_t d, int b, uid_t u, int g, int p, const char *f, ...) { (void)d; (void)b; (void)u; (void)g; CHECK(p == 0666 && !strcmp(f, "hakios-camera")); return devfs_ok ? &now : NULL; }
int seq_kprintf(const char *f, ...) { (void)f; return 0; }
kauth_cred_t kauth_cred_get(void) { return NULL; }
uid_t kauth_cred_getuid(kauth_cred_t c) { (void)c; return uid; }
proc_t current_proc(void) { return NULL; }
int proc_selfpid(void) { return 5; }
int proc_selfppid(void) { return 1; }
void proc_selfname(char *b, int s) { (void)s; b[0] = 0; }
static const char *caller = "";
vnode_t proc_getexecutablevnode(proc_t p) { (void)p; return (vnode_t)&now; }
int vnode_put(vnode_t v) { (void)v; return 0; }
int vn_getpath(vnode_t v, char *b, int *l) { (void)v; strncpy(b, caller, (size_t)*l - 1); return 0; }
#ifndef __APPLE__
size_t strlcat(char *d, const char *s, size_t n) { size_t l = strlen(d); if (l < n) { strncat(d, s, n - l - 1); } return l + strlen(s); }
#endif

struct uio { uint8_t *at; int64_t left; bool write; };
static void (*on_line)(void);           /* while a line is handed to the reader */
user_ssize_t uio_resid(struct uio *u) { return u->left; }
int
uiomove(const char *cp, int n, struct uio *u)
{
	CHECK(n >= 0 && n <= u->left);
	if (u->write) {
		memcpy((void *)(uintptr_t)cp, u->at, (size_t)n);
	} else {
		CHECK(hakios_camera_lock.held == 0);
		memcpy(u->at, cp, (size_t)n);
	}
	u->at += n;
	u->left -= n;
	if (on_line != NULL && copy_locked) {
		on_line();
	}
	return 0;
}

/* ---- the back end ---- */
static uint8_t slots[CAM_RING_SLOTS][H * LINE];
static uint32_t turn, width = W, asked_sensor, focus_a;
static bool over, good = true;
static uint64_t marked;

static bool b_over(void) { return over; }
static void
b_look(int32_t slot, struct hakios_camera_frame *f, struct cam_pixels *px)
{
	CHECK(hakios_camera_lock.held);
	px->base = (vm_offset_t)slots[slot];
	px->line_bytes = LINE;
	px->turn = turn;
	px->mark = 77;
	f->width = width;
	f->height = H;
	f->bayer = 2;
	f->line_ns = LINE_NS;
	f->frame_lines = f->frame_lines_min = f->frame_lines_max = H;
}
static bool b_good(uint64_t mark) { CHECK(hakios_camera_lock.held); marked = mark; return good; }
static void b_sensor(uint32_t w) { CHECK(hakios_camera_lock.held); asked_sensor = w; }
static void b_focus(const struct hakios_camera_command *c) { CHECK(hakios_camera_lock.held); focus_a = c->a; }
static const char *const programs[] = { "/usr/libexec/cameracaptured", NULL };
static const struct cam_backend back = { programs, b_over, b_look, b_good, b_sensor, b_focus };

static uint64_t seq;
/* frame `seq + 1' ends: its pixels are its number and its place */
static uint32_t pixel(uint64_t s, uint32_t x, uint32_t y) { return (uint32_t)(s * 311 + y * 37 + x * 5) & 0x3ff; }
static void
frame_ends(void)
{
	int32_t slot = (int32_t)(++seq % CAM_RING_SLOTS);

	for (uint32_t y = 0; y < H; y++) {
		for (uint32_t x = 0; x < LINE / 2; x++) {
			uint32_t v = pixel(seq, x, y) | 0xa800;         /* what is above the ten bits is not the pixel's */

			slots[slot][y * LINE + 2 * x] = (uint8_t)v;
			slots[slot][y * LINE + 2 * x + 1] = (uint8_t)(v >> 8);
		}
	}
	lck_mtx_lock(&hakios_camera_lock);
	cam_ring_publish(slot, &(struct cam_shot){ .sequence = seq, .time = now, .lines = 9, .again = 0x30, .dgain = 0x180 });
	lck_mtx_unlock(&hakios_camera_lock);
	last_woken = NULL;
	cam_ring_wake();
	CHECK(last_woken == &hakios_camera_ring.newest);
}

static struct { struct hakios_camera_frame f; uint8_t px[H][W * 5 / 4]; } got;
static int
dev_read(size_t bytes)
{
	struct uio u = { (uint8_t *)&got, (int64_t)bytes, false };
	int error;

	memset(&got, 0xee, sizeof(got));
	error = dev->d_read(0, &u, 0);
	CHECK(hakios_camera_ring.readers == 0 && hakios_camera_lock.held == 0 && !copy_locked);
	return error;
}
static int
dev_write(uint32_t command, uint32_t a, uint32_t b)
{
	struct hakios_camera_command c = { .command = command, .a = a, .b = b };
	struct uio u = { (uint8_t *)&c, sizeof(c), true };
	int error = dev->d_write(0, &u, 0);

	CHECK(hakios_camera_lock.held == 0);
	return error;
}
/* pixel x of a line as read: the bits taken out of the five bytes one by one */
static uint32_t
read_pixel(uint32_t x, uint32_t y)
{
	const uint8_t *q = &got.px[y][x / 4 * 5];

	return (uint32_t)q[x % 4] * 4 + (q[4] >> (x % 4 * 2)) % 4;
}
static void
check_frame(uint64_t s)
{
	CHECK(memcmp(got.f.magic, "RWFRAME1", 8) == 0 && got.f.header_bytes == sizeof(got.f) && got.f.format == 1);
	CHECK(got.f.width == W && got.f.height == H && got.f.stride == W * 5 / 4 && got.f.sequence == s);
	CHECK(got.f.exposure_lines == 9 && got.f.gain == 0x48);
	for (uint32_t y = 0; y < H; y++) {
		for (uint32_t x = 0; x < W; x++) {
			CHECK(read_pixel(x, y) == pixel(s, turn & 1 ? W - 1 - x : x, turn & 2 ? H - 1 - y : y));
		}
	}
}

static uint32_t sleeps, publish_at;
static void slept(void) { if (++sleeps == publish_at) { frame_ends(); } }
static uint32_t lines_out, laps;
static uint64_t lap_age;
/* on the third line of a copy: `laps' more frames end, the last of them lap_age ago */
static void
lap(void)
{
	if (++lines_out == 3) {
		for (uint32_t i = 0; i < laps; i++) {
			frame_ends();
		}
		now += lap_age;
	}
}
static int
lapped_read(uint32_t n, uint64_t age)
{
	int error;

	frame_ends();
	lines_out = 0;
	laps = n;
	lap_age = age;
	on_line = lap;
	error = dev_read(sizeof(got));
	on_line = NULL;
	return error;
}

static bool woken;
static bool wake_when_wanted(void) { woken = cam_ring_wanted(); return woken; }
static void open_later(void) { if (++sleeps == 3) { CHECK(dev->d_open(0, 0, 0, NULL) == 0); hakios_camera_ring.last_read = now; } }
static void reader_leaves(void) { if (++sleeps == 4) { hakios_camera_ring.readers = 0; } }

/* the colour a pattern has at a place: 0 red, 1 green, 2 blue */
static uint32_t
colour(uint32_t order, uint32_t x, uint32_t y)
{
	static const char *const cell[4] = { "RGGB", "GRBG", "GBRG", "BGGR" };
	char c = cell[order][(y & 1) * 2 + (x & 1)];

	return c == 'R' ? 0 : c == 'G' ? 1 : 2;
}

int
main(void)
{
	uint32_t l, a;
	uint64_t start;

	for (uint32_t order = 0; order < 4; order++) {
		for (uint32_t t = 0; t < 4; t++) {
			for (uint32_t i = 0; i < 16; i++) {
				uint32_t x = i & 3, y = i >> 2;

				CHECK(colour(cam_bayer_turn(order, t), x, y) == colour(order, t & 1 ? 3 - x : x, t & 2 ? 3 - y : y));
			}
		}
	}

	devfs_ok = false;
	CHECK(hakios_camera_node_make(&back) == -1);
	devfs_ok = true;
	CHECK(hakios_camera_node_make(&back) == 7);

	/* who may open it, and when */
	strict = 1;
	uid = 501;
	caller = "/usr/bin/anything";
	CHECK(dev->d_open(0, 0, 0, NULL) == EPERM && !hakios_camera_ring.open);
	caller = programs[0];
	over = true;
	CHECK(dev->d_open(0, 0, 0, NULL) == EIO && !hakios_camera_ring.open);
	over = false;
	hakios_camera_ring.failed = true;
	CHECK(dev->d_open(0, 0, 0, NULL) == 0 && hakios_camera_ring.open && !hakios_camera_ring.failed);

	/* no frame: five seconds while the camera comes up, one while it runs */
	start = now;
	CHECK(dev_read(sizeof(got)) == EAGAIN && now - start >= 5000 * MS && now - start < 5300 * MS);
	cam_ring_begin();
	start = now;
	CHECK(dev_read(sizeof(got)) == EAGAIN && now - start >= 1000 * MS && now - start < 1300 * MS);

	/* a frame that comes while the reader waits; each once; every way it can be turned */
	on_sleep = slept;
	for (turn = 0; turn < 4; turn++) {
		sleeps = 0;
		publish_at = 3;
		CHECK(dev_read(sizeof(got)) == 0 && sleeps == 3);
		check_frame(seq);
		CHECK(got.f.bayer == (2 ^ turn) && marked == 77);
	}
	turn = CAM_TURN_HALF;
	on_sleep = NULL;
	CHECK(dev_read(sizeof(got)) == EAGAIN);
	/* the newest is given, not the next */
	frame_ends();
	frame_ends();
	CHECK(dev_read(sizeof(got)) == 0);
	check_frame(seq);
	CHECK(dev_read(sizeof(got)) == EAGAIN);
	/* a buffer of the header's size, and one that ends inside a line */
	frame_ends();
	CHECK(dev_read(sizeof(got.f)) == 0 && got.f.height == H && got.px[0][0] == 0xee);
	frame_ends();
	CHECK(dev_read(sizeof(got.f) + W * 5 / 4 + 3) == 0 && got.px[1][2] != 0xee && got.px[1][3] == 0xee);

	/* the hardware comes round to the slot while it is copied */
	CHECK(lapped_read(2, 100 * MS) == 0);
	CHECK(lapped_read(3, 1 * MS) == 0);
	CHECK(lapped_read(3, 6 * MS) == EAGAIN && hakios_camera_ring.lapped == 1);
	CHECK(lapped_read(4, 0) == EAGAIN && hakios_camera_ring.lapped == 2);
	good = false;
	frame_ends();
	CHECK(dev_read(sizeof(got)) == EAGAIN);
	good = true;
	width = CAM_LINE_PIXELS + 4;
	frame_ends();
	CHECK(dev_read(sizeof(got)) == EIO);
	width = W;

	/* commands */
	CHECK(dev_write(HAKIOS_CAMERA_SENSOR, 4, 0) == 0 && asked_sensor == 4);
	CHECK(dev_write(HAKIOS_CAMERA_FOCUS, 600, 0) == 0 && focus_a == 600);
	CHECK(dev_write(HAKIOS_CAMERA_KEEP, 0, 0) == 0 && dev_write(9, 0, 0) == EINVAL);
	{
		uint8_t few[8] = { 0 };
		struct uio u = { few, sizeof(few), true };

		CHECK(dev->d_write(0, &u, 0) == EINVAL);
	}
	CHECK(!cam_ring_manual(&l, &a) && !cam_ring_manual_over());
	CHECK(dev_write(HAKIOS_CAMERA_EXPOSURE, 500, 64) == 0);
	CHECK(cam_ring_manual(&l, &a) && l == 500 && a == 64 && !cam_ring_manual(&l, &a));
	now += 1900 * MS;
	CHECK(!cam_ring_manual_over() && hakios_camera_ring.manual);
	CHECK(dev_write(HAKIOS_CAMERA_EXPOSURE, 400, 32) == 0);
	now += 1900 * MS;
	CHECK(!cam_ring_manual_over());
	now += 200 * MS;
	CHECK(cam_ring_manual_over() && !cam_ring_manual_over() && !hakios_camera_ring.manual);
	CHECK(dev_write(HAKIOS_CAMERA_EXPOSURE, 400, 32) == 0 && dev_write(HAKIOS_CAMERA_EXPOSURE, 0, 0) == 0);
	CHECK(!hakios_camera_ring.manual && !cam_ring_manual(&l, &a));

	/* the end: the slots are nobody's, and no frame of this stream is given afterwards */
	frame_ends();
	hakios_camera_ring.readers = 1;
	sleeps = 0;
	on_sleep = reader_leaves;
	lck_mtx_lock(&hakios_camera_lock);
	cam_ring_end();
	lck_mtx_unlock(&hakios_camera_lock);
	CHECK(sleeps == 4 && !hakios_camera_ring.running);
	on_sleep = NULL;
	CHECK(dev_read(sizeof(got)) == EAGAIN);

	/* a stream is wanted while the node is open and read, and goes down two seconds after */
	CHECK(cam_ring_wanted());
	now += 1900 * MS;
	CHECK(cam_ring_wanted());
	now += 200 * MS;
	CHECK(!cam_ring_wanted());
	hakios_camera_ring.last_read = now;
	CHECK(cam_ring_wanted() && dev->d_close(0, 0, 0, NULL) == 0 && !cam_ring_wanted());
	sleeps = 0;
	on_sleep = open_later;
	cam_ring_wait(wake_when_wanted);
	CHECK(woken && sleeps == 3);
	on_sleep = NULL;

	/* a stream that failed: EIO at once, until the next open */
	last_woken = NULL;
	cam_ring_fail();
	CHECK(last_woken == &hakios_camera_ring.newest && !cam_ring_wanted());
	start = now;
	CHECK(dev_read(sizeof(got)) == EIO && now == start);
	CHECK(dev->d_open(0, 0, 0, NULL) == 0 && cam_ring_wanted());

	if (failures != 0) {
		printf("camera_core_test: %d failure(s)\n", failures);
		return 1;
	}
	printf("camera_core_test: ok (every turn and colour order, the waits, the frames once each, the ring lapped, the commands, "
	    "the stream's end and its failure)\n");
	return 0;
}
