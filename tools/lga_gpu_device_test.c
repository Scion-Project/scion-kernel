/* SPDX-License-Identifier: MIT-0 */
/*
 * drivers/soc/lga/gpu/hakios.lga_gpu_device.c on a computer, as it is: its thread, and programs that come, draw, wait, go
 * and die at the same time, over tools/lga_gpu_phone_model.h's phone and XNU's locks as tools/xnu_threads.h has them.
 * tools/lga-gpu-device-test.sh builds and runs it, twice: once with the address and undefined-behaviour sanitizers, once
 * with the one for threads; and then against copies of the files with one mistake in each.
 */
#include <stdio.h>

static _Atomic int checks, failed;
#define CHECK(x) do { checks++; if (!(x)) { if (failed++ < 20) printf("lga_gpu_device_test: FAILED line %d: %s\n", __LINE__, #x); } } while (0)

#include "xnu_threads.h"
#include "lga_gpu_phone_model.h"
#include "pvr_program_model.h"
#include "hakios.lga_gpu_device.c"

#define P(n) PVR_USER_JOB(PVR_USER_PICTURES, n)
#define G(n) PVR_USER_JOB(PVR_USER_COMPUTE, n)

/* -- what the file asks the others for -- */

static pthread_mutex_t asleep = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t awake = PTHREAD_COND_INITIALIZER;
static bool asked;
static atomic_uint published, sleeps, idle_sleeps;
static atomic_uint_fast64_t flushed;

void hakios_pvr_publish(void) { published++; }
void FlushPoC_DcacheRegion(vm_offset_t va, size_t length) { (void)va; flushed += length; }

void
hakios_lga_gpu_wake(void)
{
	pthread_mutex_lock(&asleep);
	asked = true;
	pthread_cond_signal(&awake);
	pthread_mutex_unlock(&asleep);
}

/* the firmware works while the kernel's thread sleeps, one millisecond of the phone's at a time */
void
hakios_lga_gpu_sleep(uint32_t ms)
{
	uint32_t early = 0;

	/* the look came to an end: nothing is held */
	CHECK(!lck_mine(&lock) && ms != 0);
	sleeps++;
	idle_sleeps += ms > 1;
	for (uint32_t i = 0; i < ms && !early; i++) {
		struct timespec t;
		lck_mtx_lock(&lock);
		early = fw.n_ran;
		fw.unflushed = 0;       /* a job that found no room is written and never told of; what is told of tools/pvr_queue_test.c sees */
		wait_ms(NULL, 1);
		early = fw.n_ran != early;              /* its interrupt */
		lck_mtx_unlock(&lock);
		clock_gettime(CLOCK_REALTIME, &t);
		t.tv_nsec += 200000;
		if (t.tv_nsec >= 1000000000) { t.tv_nsec -= 1000000000; t.tv_sec++; }
		pthread_mutex_lock(&asleep);
		if (!asked) pthread_cond_timedwait(&awake, &asleep, &t);
		early |= asked;
		asked = false;
		pthread_mutex_unlock(&asleep);
	}
}

/* -- a program's side: what hakios.pvr.cpp is there -- */

struct owned {
	struct hakios_pvr_memory m;
	uint64_t pa, size;
	atomic_uint back, kept;
};

static atomic_uint owned_out;

static uint64_t
owned_where(struct hakios_pvr_memory *m, uint64_t off, uint64_t *len)
{
	const struct owned *o = (const struct owned *)m;
	*len = o->size - off;
	return o->pa + off;
}

static void
owned_back(struct hakios_pvr_memory *m)
{
	struct owned *o = (struct owned *)m;
	/* it may take the lock itself */
	CHECK(!lck_mine(&lock));
	CHECK(o->back++ == 0);
	owned_out--;
}

static void owned_keep(struct hakios_pvr_memory *m) { ((struct owned *)m)->kept++; }

static struct owned *
own(uint64_t size)
{
	static _Atomic uint64_t next = 0x900000000ull;
	struct owned *o = calloc(1, sizeof(*o));        /* never freed: looked at in the end */
	o->m = (struct hakios_pvr_memory){ owned_where, owned_back, 0, NULL };
	o->pa = atomic_fetch_add(&next, round_page(size));
	o->size = size;
	owned_out++;
	return o;
}

/* a surface's memory in a connection */
static uint32_t
map_surface(struct hakios_pvr_connection *c, uint32_t surface)
{
	struct owned *o = own(0x4000);
	uint64_t gpu_va;
	uint32_t h;
	o->m.surface = surface;
	CHECK(hakios_pvr_add(c, PVR_USER_GENERAL, 0x4000, false, &o->m, &h, &gpu_va) == 0);
	return h;
}

static struct pvr_user_status *
a_page(void)
{
	return calloc(1, sizeof(struct pvr_user_status));
}

static void
wait_until(bool (*so)(void))
{
	const uint64_t start = mach_absolute_time();
	while (!so() && mach_absolute_time() - start < 20000000000ull) usleep(200);
	CHECK(so());
}

static bool
nobody(void)
{
	bool none;
	lck_mtx_lock(&lock);
	none = all.first == NULL && connections == 0;
	lck_mtx_unlock(&lock);
	return none;
}
static bool all_back(void) { return owned_out == 0; }

static struct hakios_pvr_connection *closed;
static bool
at_its_end(void)
{
	bool gone;
	lck_mtx_lock(&lock);
	gone = closed->gone;
	lck_mtx_unlock(&lock);
	return gone;
}

static pthread_t gpu;
static uint64_t pieces_before;

static void *
gpu_thread(void *p)
{
	(void)p;
	hakios_lga_gpu_device(&work);
}

static bool device_page(uint64_t pa) { return pa >= XNU_PA && pa < XNU_PA + XNU_ARENA; }

static void
device_forget(void)
{
	draw_there(&boot.share, device_page, 14);
}

static void
begin(void)
{
	struct hakios_pvr_connection *c = (void *)1;
	struct pvr_user_status *page = a_page();

	fresh();
	phone.ranges[0] = 1ull << 38 | 0x7ffffull << 19;
	mem[(boot.share.osdata + PVR71_OD_FIRMWARE) / 4] = PVR71_OD_FW_TWO;
	CHECK(lga_gpu_work_memory(&work, &whw, &boot) == NULL && lga_gpu_work_queues(&work) == NULL);
	device_forget();
	phone.restarted = device_forget;
	fw.compute = core_grid;
	/* before there is a GPU */
	CHECK(hakios_pvr_open(page, &c) == ENODEV && c == NULL && arena.pieces == 0 && connections == 0);
	CHECK(hakios_pvr_drawn(NULL, 5, 0));
	CHECK(pthread_create(&gpu, NULL, gpu_thread, NULL) == 0);
	while (published == 0) usleep(100);
	free(page);
}

/* with the lock, as the models are the firmware's */
#define LOCKED(...) do { lck_mtx_lock(&lock); __VA_ARGS__; lck_mtx_unlock(&lock); } while (0)

#define LONG    10000000000ull

static int
wait_for(struct hakios_pvr_connection *c, uint64_t job, uint64_t ns)
{
	struct pvr_user_wait w = { .job = job, .ns = ns, .state = 99 };
	const uint64_t start = mach_absolute_time();
	const int why = hakios_pvr_wait(c, &w);
	/* woken, not only out of time */
	CHECK(ns != LONG || mach_absolute_time() - start < LONG / 2);
	return why != 0 ? -why : (int)w.state;
}

static bool
drawn_soon(uint32_t surface)
{
	const uint64_t start = mach_absolute_time();
	const bool drawn = hakios_pvr_drawn(NULL, surface, LONG);
	CHECK(mach_absolute_time() - start < LONG / 2);
	return drawn;
}

static void
test_one(void)
{
	struct pvr_user_status *page = a_page();
	struct hakios_pvr_connection *c;
	struct pvr_user_job j = a_picture(1080, 2424), k = a_grid(), bad = j;
	struct pvr_user_info info;
	struct owned *a = own(0x8000), *b = own(0x4000), *none = own(0x4000), *odd = own(0x1000);
	uint32_t h, h2, surface[2];
	uint64_t gpu_va = 0, start;

	hakios_pvr_info(&info);
	CHECK(info.version == PVR_USER_VERSION && info.page == 0x4000 && info.core[0] == 71 && info.core[3] == 1212 && info.memory_most == 0x100000000ull);
	CHECK(hakios_pvr_open(page, &c) == 0 && c != NULL && connections == 1);
	CHECK(hakios_pvr_add(c, PVR_USER_GENERAL, 0x8000, false, &a->m, &h, &gpu_va) == 0 && h != 0 && gpu_va >= PVR_HEAP_GENERAL_BASE);
	CHECK(hakios_pvr_add(c, PVR_USER_SHADERS, 0x4000, true, &b->m, &h2, &gpu_va) == 0 && h2 != h && gpu_va >= PVR_HEAP_USC_BASE);
	/* refused: it comes back at once, or when what was mapped of it is gone */
	{
		uint32_t handle = 7;
		CHECK(hakios_pvr_add(c, PVR_USER_HEAPS, 0x4000, false, &none->m, &handle, &gpu_va) == EINVAL && handle == 0 && none->back == 1);
		handle = 7;
		CHECK(hakios_pvr_add(c, PVR_USER_GENERAL, 0x4000, false, &odd->m, &handle, &gpu_va) == EINVAL && handle == 0);
		for (int i = 0; i < 20000 && odd->back == 0; i++) usleep(100);
		CHECK(odd->back == 1);
	}
	CHECK(hakios_pvr_keep(c, h, owned_keep) == &a->m && a->kept == 1 && !hakios_pvr_keep(c, 77, owned_keep) && !hakios_pvr_keep(c, 0, owned_keep));
	CHECK(hakios_pvr_submit(c, &j) == 0 && j.number == P(1) && hakios_pvr_submit(c, &k) == 0 && k.number == G(1));
	CHECK(wait_for(c, P(1), LONG) == PVR_USER_DONE && wait_for(c, G(1), LONG) == PVR_USER_DONE);
	CHECK(os_atomic_load(&page->over[0], acquire) == 1 && os_atomic_load(&page->over[1], acquire) == 1 && page->failed == 0);
	CHECK(wait_for(c, P(2), LONG) == -EINVAL && wait_for(c, P(0), 0) == -EINVAL);
	bad.pass.width = 0;
	CHECK(hakios_pvr_submit(c, &bad) == EINVAL);
	/* more than the queue holds: whoever sends too much sleeps */
	for (int i = 0; i < 300; i++) CHECK(hakios_pvr_submit(c, i % 3 ? &j : &k) == 0);
	CHECK(wait_for(c, j.number, LONG) == PVR_USER_DONE && j.number == P(201) && wait_for(c, k.number, LONG) == PVR_USER_DONE);
	/* freed: back when nothing uses it, and its handle is nobody's */
	CHECK(hakios_pvr_submit(c, &j) == 0 && hakios_pvr_free(c, h) == 0 && hakios_pvr_free(c, h) == EINVAL && !hakios_pvr_keep(c, h, owned_keep));
	for (int i = 0; i < 20000 && a->back == 0; i++) usleep(100);
	CHECK(a->back == 1 && b->back == 0 && wait_for(c, j.number, 0) == PVR_USER_DONE);
	/* a wait that ends before the job does */
	surface[0] = map_surface(c, 5); surface[1] = map_surface(c, 6); (void)map_surface(c, 0);
	LOCKED(fw.hold_jobs = true);
	CHECK(hakios_pvr_submit(c, &j) == 0 && wait_for(c, j.number, 0) == PVR_USER_NOT_YET);
	start = mach_absolute_time();
	CHECK(wait_for(c, j.number, 5000000) == PVR_USER_NOT_YET && mach_absolute_time() - start >= 5000000);
	{
		/* and the surface it draws */
		const struct pvr_user_written w = { .job = j.number, .surface = 5 }, wrong = { .job = P(9999), .surface = 6 };
		const struct pvr_user_written foreign = { .job = j.number, .surface = 7 }, none = { .job = j.number };
		CHECK(hakios_pvr_written(c, &w) == 0 && hakios_pvr_written(c, &wrong) == EINVAL);
		/* a surface that is not here, no surface, and one that was */
		CHECK(hakios_pvr_written(c, &foreign) == EINVAL && hakios_pvr_drawn(NULL, 7, 0) && hakios_pvr_written(c, &none) == EINVAL && hakios_pvr_drawn(NULL, 0, 0));
		CHECK(hakios_pvr_free(c, surface[1]) == 0 && hakios_pvr_written(c, &(struct pvr_user_written){ .job = j.number, .surface = 6 }) == EINVAL);
		CHECK(!hakios_pvr_drawn(NULL, 5, 0) && hakios_pvr_drawn(NULL, 6, 0) && !hakios_pvr_drawn(NULL, 5, 3000000));
		/* another connection sees it, this one does not wait for itself, and one opened now knows of it from the start */
		{
			struct pvr_user_status *other_page = a_page();
			struct hakios_pvr_connection *other;
			CHECK(hakios_pvr_open(other_page, &other) == 0 && os_atomic_load(&other_page->drawing, acquire) == 1);
			CHECK(os_atomic_load(&page->drawing, acquire) == 0 && hakios_pvr_drawn(c, 5, 0) && !hakios_pvr_drawn(other, 5, 0));
			CHECK(hakios_pvr_written(c, &w) == 0 && os_atomic_load(&other_page->drawing, acquire) == 2);
			LOCKED(fw.hold_jobs = false; phone.rung = true);
			CHECK(drawn_soon(5) && wait_for(c, j.number, LONG) == PVR_USER_DONE && os_atomic_load(&other_page->drawing, acquire) == 0);
			hakios_pvr_close(other);
			hakios_pvr_drop(other);
			free(other_page);
		}
		CHECK(drawn_soon(5) && wait_for(c, j.number, 0) == PVR_USER_DONE);
		CHECK(hakios_pvr_written(c, &w) == 0 && hakios_pvr_drawn(NULL, 5, 0));        /* over already */
	}
	/* nothing to do: the thread rests */
	usleep(20000);
	{
		const unsigned before = sleeps;
		usleep(50000);
		CHECK(sleeps - before <= 2);
	}
	hakios_pvr_close(c);
	CHECK(hakios_pvr_submit(c, &j) == ENODEV && wait_for(c, P(1), LONG) == -ENODEV && hakios_pvr_free(c, h2) == ENODEV && !hakios_pvr_keep(c, h2, owned_keep));
	{
		struct owned *late = own(0x4000);
		CHECK(hakios_pvr_add(c, PVR_USER_GENERAL, 0x4000, false, &late->m, &h, &gpu_va) == ENODEV && late->back == 1);
	}
	hakios_pvr_close(c);
	wait_until(all_back);
	closed = c;
	wait_until(at_its_end);
	hakios_pvr_drop(c);
	wait_until(nobody);
	free(page);
	CHECK(b->back == 1 && arena.pieces == pieces_before);
}

/* one that stays asleep until somebody else ends it */
static struct { struct hakios_pvr_connection *c; uint64_t job; atomic_int answer; int what; } sleeper;

static void *
sleeps_for(void *p)
{
	struct pvr_user_job j = a_picture(64, 64);
	(void)p;
	switch (sleeper.what) {
	case 0: sleeper.answer = wait_for(sleeper.c, sleeper.job, LONG); break;
	case 1: while ((sleeper.answer = -hakios_pvr_submit(sleeper.c, &j)) == 0) { } break;
	default: sleeper.answer = drawn_soon(8); break;
	}
	return NULL;
}

/* a program that is closed, or killed, while it waits */
static void
test_ends(void)
{
	for (int what = 0; what < 3; what++) for (int killed = 0; killed < 2; killed++) {
		struct pvr_user_status *page = a_page();
		struct pvr_user_job j = a_picture(64, 64);
		struct hakios_pvr_connection *c;
		uint64_t start;
		pthread_t t;

		CHECK(hakios_pvr_open(page, &c) == 0);
		(void)map_surface(c, 8);
		LOCKED(fw.hold_jobs = true);
		CHECK(hakios_pvr_submit(c, &j) == 0);
		{
			const struct pvr_user_written w = { .job = j.number, .surface = 8 };
			CHECK(hakios_pvr_written(c, &w) == 0);
		}
		sleeper.c = c; sleeper.job = j.number; sleeper.what = what; sleeper.answer = 1000;
		CHECK(pthread_create(&t, NULL, sleeps_for, NULL) == 0);
		usleep(20000);
		CHECK(sleeper.answer == 1000 || what == 1);
		start = mach_absolute_time();
		if (killed) atomic_store(&xnu.abort, true); else hakios_pvr_close(c);
		if (what == 2 && !killed) LOCKED(fw.hold_jobs = false; phone.rung = true);
		pthread_join(t, NULL);
		CHECK(mach_absolute_time() - start < 1000000000);
		CHECK(sleeper.answer == (what == 2 ? !killed : killed ? -EINTR : -ENODEV));
		atomic_store(&xnu.abort, false);
		LOCKED(fw.hold_jobs = false; phone.rung = true);
		hakios_pvr_close(c);
		hakios_pvr_drop(c);
		free(page);
		wait_until(nobody);
		CHECK(hakios_pvr_drawn(NULL, 8, 0) && arena.pieces == pieces_before);
	}
}

/*
 * A connection goes and one of its jobs was never told of. Its context's own memory takes a look longer than the job, so
 * that does not come of itself today; were it so, whoever waits for the surface would wait for nobody. Made by hand
 */
static void
test_goes_first(void)
{
	struct pvr_user_status *page = a_page();
	struct hakios_pvr_connection *c;
	pthread_t t;

	CHECK(hakios_pvr_open(page, &c) == 0);
	LOCKED({
		lck_mtx_lock(&shown_lock);
		c->client.line[PVR_USER_PICTURES].sent = 1;
		CHECK(pvr_shown_add(&shown, c, P(1), 8));
		lck_mtx_unlock(&shown_lock);
	});
	CHECK(!hakios_pvr_drawn(NULL, 8, 3000000));
	sleeper.what = 2; sleeper.answer = 1000;
	CHECK(pthread_create(&t, NULL, sleeps_for, NULL) == 0);
	usleep(20000);
	CHECK(sleeper.answer == 1000);
	hakios_pvr_close(c);
	hakios_pvr_drop(c);
	wait_until(nobody);
	pthread_join(t, NULL);
	CHECK(sleeper.answer == 1 && shown.n == 0);
	free(page);
}

/* -- many at once -- */

#define PROGRAMS_AT_ONCE        6
static atomic_uint pictures_sent;

static void *
program(void *p)
{
	unsigned seed = (unsigned)(uintptr_t)p * 77 + 1;

	for (int life = 0; life < 6; life++) {
		struct pvr_user_status *page = a_page();
		struct hakios_pvr_connection *c;
		uint32_t handle[4] = { 0 };
		uint64_t last = 0, gpu_va;

		CHECK(hakios_pvr_open(page, &c) == 0);
		for (uint32_t i = 1; i < 5; i++) (void)map_surface(c, i);
		for (int i = 0; i < 40; i++) {
			const int what = rand_r(&seed) % 6, at = rand_r(&seed) % 4;
			struct pvr_user_job j = rand_r(&seed) % 2 ? a_picture(64 + 64 * (rand_r(&seed) % 4), 256) : a_grid();

			if (what == 0 && handle[at] == 0) {
				struct owned *o = own(0x4000u << rand_r(&seed) % 4);
				CHECK(hakios_pvr_add(c, PVR_USER_GENERAL, o->size, rand_r(&seed) % 2, &o->m, &handle[at], &gpu_va) == 0);
			} else if (what == 1 && handle[at] != 0) {
				CHECK(hakios_pvr_free(c, handle[at]) == 0);
				handle[at] = 0;
			} else if (what == 2 && last != 0) {
				CHECK(wait_for(c, last, LONG) == PVR_USER_DONE);
			} else {
				struct pvr_user_written w = { .surface = 1 + rand_r(&seed) % 4 };
				CHECK(hakios_pvr_submit(c, &j) == 0);
				w.job = last = j.number;
				CHECK(hakios_pvr_written(c, &w) == 0);
				pictures_sent++;
				if (what == 3) CHECK(drawn_soon(rand_r(&seed) % 5));
			}
		}
		if (life % 2) CHECK(last == 0 || wait_for(c, last, LONG) == PVR_USER_DONE);
		CHECK(os_atomic_load(&page->failed, acquire) == 0);
		hakios_pvr_close(c);
		if (life % 3 == 0) usleep(3000);
		hakios_pvr_drop(c);
		free(page);
	}
	return NULL;
}

static void
test_many(void)
{
	struct hakios_pvr_connection *c[CONNECTIONS_MOST + 1];
	struct pvr_user_status *page = a_page();
	pthread_t t[PROGRAMS_AT_ONCE];

	for (uintptr_t i = 0; i < PROGRAMS_AT_ONCE; i++) CHECK(pthread_create(&t[i], NULL, program, (void *)i) == 0);
	for (int i = 0; i < PROGRAMS_AT_ONCE; i++) pthread_join(t[i], NULL);
	wait_until(nobody);
	wait_until(all_back);
	CHECK(pictures_sent > 300 && shown.n == 0 && arena.pieces == pieces_before);
	/* so many and no more */
	for (uint32_t i = 0; i < CONNECTIONS_MOST; i++) CHECK(hakios_pvr_open(page, &c[i]) == 0);
	CHECK(hakios_pvr_open(page, &c[CONNECTIONS_MOST]) == ENOMEM && connections == CONNECTIONS_MOST);
	hakios_pvr_close(c[0]);
	hakios_pvr_drop(c[0]);
	for (int why = ENOMEM, i = 0; i < 10000 && why != 0; i++) {
		usleep(100);
		why = hakios_pvr_open(page, &c[0]);
		CHECK(why == 0 || why == ENOMEM);
	}
	for (uint32_t i = 0; i < CONNECTIONS_MOST; i++) {
		hakios_pvr_close(c[i]);
		hakios_pvr_drop(c[i]);
	}
	wait_until(nobody);
	/* the kernel has no memory */
	arena.none = true;
	CHECK(hakios_pvr_open(page, &c[0]) == ENOMEM && connections == 0);
	arena.none = false;
	free(page);
	CHECK(arena.pieces == pieces_before && flushed > 0);
}

/* a job that hangs, one that nobody ever ends, and a GPU that is lost */
static void
test_trouble(void)
{
	struct pvr_user_status *page = a_page();
	struct pvr_user_job j = a_picture(64, 64);
	struct hakios_pvr_connection *c;
	struct owned *a = own(0x4000);
	uint64_t gpu_va;
	uint32_t h;

	CHECK(hakios_pvr_open(page, &c) == 0 && hakios_pvr_add(c, PVR_USER_GENERAL, 0x4000, false, &a->m, &h, &gpu_va) == 0);
	(void)map_surface(c, 9);
	CHECK(hakios_pvr_submit(c, &j) == 0 && wait_for(c, P(1), LONG) == PVR_USER_DONE);
	LOCKED({
		const uint32_t say[7] = { PVR71_MSG_RESET, 0, c->client.draw.fragment.id, 1, 0, 2, 0 };
		fw.hang_job = c->client.draw.fragment.id << 16 | 2;
		memcpy(phone.say, say, sizeof(say));
		phone.say_n = 7; phone.say_on_hang = true; phone.say_times = 1;
	});
	CHECK(hakios_pvr_submit(c, &j) == 0);
	{
		const struct pvr_user_written w = { .job = j.number, .surface = 9 };
		CHECK(hakios_pvr_written(c, &w) == 0 && drawn_soon(9));
	}
	CHECK(wait_for(c, P(2), LONG) == PVR_USER_FAILED);
	CHECK(os_atomic_load(&page->over[0], acquire) == 2 && page->failed == 1);
	CHECK(hakios_pvr_submit(c, &j) == 0 && wait_for(c, P(3), LONG) == PVR_USER_DONE);
	/* the firmware stands still and does not start again: whoever waits is told */
	LOCKED(fw.hold_jobs = true; phone.no_start = 5);
	CHECK(hakios_pvr_submit(c, &j) == 0);
	/* many short sleeps, each of them far longer on a computer that runs this in the background */
	CHECK(wait_for(c, P(4), 600000000000ull) == PVR_USER_FAILED);
	CHECK(hakios_pvr_submit(c, &j) == ENODEV);
	{
		struct hakios_pvr_connection *late;
		CHECK(hakios_pvr_open(page, &late) == ENODEV && late == NULL);
	}
	hakios_pvr_close(c);
	hakios_pvr_drop(c);
	usleep(10000);
	/* nobody can say what the GPU still writes to: it keeps what it has */
	CHECK(a->back == 0 && connections == 1);
	free(page);
	LOCKED(CHECK(fw.wrong == 0 && draw.wrong == 0));
}

int
main(void)
{
	mem = malloc(PVR71_RAW_SIZE);
	begin();
	pieces_before = arena.pieces;
	CHECK(!hakios_pvr_used());
	test_one();
	CHECK(hakios_pvr_used());                       /* nobody has it now: what was drawn is still to be read */
	test_ends();
	test_goes_first();
	test_many();
	LOCKED(CHECK(fw.wrong == 0 && draw.wrong == 0 && fw.unflushed == 0));
	test_trouble();
	printf("lga_gpu_device_test: %d checks, %d failed\n", checks, failed);
	fflush(stdout);
	_exit(failed != 0);                             /* the GPU's thread goes on for ever */
}
