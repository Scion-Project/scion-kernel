// SPDX-License-Identifier: MIT-0
/*
 * The few functions of the kernel that the Pixel 10's always-on core's driver and its clients use, over this machine's own
 * threads: tools/lga-aoc-test.sh puts this file in the place of every kernel header those files name. Threads are real, so
 * two sides that go wrong together go wrong here; time runs TIME_SCALE times as fast. The functions that need the made-up
 * phone are tools/aoc_model.h's.
 */
#ifndef LGA_AOC_KERNEL_H
#define LGA_AOC_KERNEL_H

#include <errno.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifndef TIME_SCALE
#define TIME_SCALE      10
#endif

#ifndef __unused
#define __unused __attribute__((unused))
#endif
#define __startup_func
/* what starts at boot: the first eight that ask, in the order the files are linked */
void test_at_boot(void (*f)(void));
#define STARTUP(a, b, f) __attribute__((constructor)) static void at_boot_##f(void) { test_at_boot(f); }

int say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
bool PE_parse_boot_argn(const char *name, void *value, int size);
bool lga_board_is_phone(void);

typedef int wait_result_t, kern_return_t;
typedef void *thread_call_t, *thread_call_param_t, *event_t;
typedef uintptr_t vm_offset_t;
typedef size_t vm_size_t;
typedef struct thread { pthread_t p; } *thread_t;
#define KERN_SUCCESS            0
#define KERN_FAILURE            5
#define NSEC_PER_USEC           1000ull
#define NSEC_PER_MSEC           1000000ull
#define NSEC_PER_SEC            1000000000ull
#define VM_WIMG_WCOMB           6
#define PAGE_SIZE               16384

/* ---- threads ---- */
struct test_run { void (*run)(void *, wait_result_t); void *arg; };
static inline void *
test_runs(void *a)
{
	struct test_run r = *(struct test_run *)a;

	free(a);
	r.run(r.arg, 0);
	return NULL;
}
static inline kern_return_t
kernel_thread_start(void (*run)(void *, wait_result_t), void *arg, thread_t *thread)
{
	struct test_run *r = malloc(sizeof(*r));
	pthread_t p;

	*r = (struct test_run){ run, arg };
	*thread = NULL;
	if (pthread_create(&p, NULL, test_runs, r) != 0) {
		return KERN_FAILURE;
	}
	pthread_detach(p);
	return KERN_SUCCESS;
}
static inline void test_nothing(__unused thread_t t) {}
#define current_thread()                NULL
#define thread_terminate                test_nothing
#define thread_deallocate               test_nothing
#define thread_set_thread_name(t, n)    test_nothing(t)

/* ---- time ---- */
static inline uint64_t
test_real_ns(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return (uint64_t)t.tv_sec * NSEC_PER_SEC + (uint64_t)t.tv_nsec;
}
static inline uint64_t mach_absolute_time(void) { return test_real_ns() * TIME_SCALE; }
static inline void absolutetime_to_nanoseconds(uint64_t t, uint64_t *ns) { *ns = t; }
static inline void nanoseconds_to_absolutetime(uint64_t ns, uint64_t *t) { *t = ns; }
static inline void
clock_interval_to_deadline(uint32_t n, uint64_t unit, uint64_t *deadline)
{
	*deadline = mach_absolute_time() + n * unit;
}
static inline void
test_sleep_ns(uint64_t ns)
{
	struct timespec t = { (time_t)(ns / TIME_SCALE / NSEC_PER_SEC), (long)(ns / TIME_SCALE % NSEC_PER_SEC) };

	nanosleep(&t, NULL);
}
static inline void delay_for_interval(uint32_t n, uint64_t unit) { test_sleep_ns(n * unit); }
static inline void IOSleep(unsigned ms) { test_sleep_ns(ms * NSEC_PER_MSEC); }

struct test_call { void (*f)(thread_call_param_t, thread_call_param_t); void *arg; uint64_t deadline; };
static inline thread_call_t
thread_call_allocate(void (*f)(thread_call_param_t, thread_call_param_t), void *arg)
{
	struct test_call *c = calloc(1, sizeof(*c));

	*c = (struct test_call){ f, arg, 0 };
	return c;
}
static inline void
test_call_runs(void *a, __unused wait_result_t r)
{
	struct test_call *c = a;
	uint64_t now = mach_absolute_time();

	if (c->deadline > now) {
		test_sleep_ns(c->deadline - now);
	}
	c->f(c->arg, NULL);
}
static inline void
thread_call_enter_delayed(thread_call_t which, uint64_t deadline)
{
	struct test_call *c = which;
	thread_t t;

	c->deadline = deadline;
	kernel_thread_start(test_call_runs, c, &t);
}

/* ---- sleeping on an address: one lock and one bell for everybody; whoever wakes looks for himself, as in the kernel ---- */
extern pthread_mutex_t test_sleepers;
extern pthread_cond_t test_wakes;
extern uint64_t test_wake_count;
extern __thread uint64_t test_asserted, test_until;
#define THREAD_UNINT            0
#define THREAD_CONTINUE_NULL    NULL
#define PWAIT                   0
static inline struct timespec
test_when(uint64_t ns)
{
	struct timespec t;

	clock_gettime(CLOCK_REALTIME, &t);
	ns = ns / TIME_SCALE + (uint64_t)t.tv_nsec;
	t.tv_sec += (time_t)(ns / NSEC_PER_SEC);
	t.tv_nsec = (long)(ns % NSEC_PER_SEC);
	return t;
}
static inline void
wakeup(__unused const void *event)
{
	pthread_mutex_lock(&test_sleepers);
	test_wake_count++;
	pthread_cond_broadcast(&test_wakes);
	pthread_mutex_unlock(&test_sleepers);
}
#define thread_wakeup(e)        wakeup(e)
static inline void
assert_wait_timeout(__unused event_t event, __unused int how, uint32_t n, uint64_t unit)
{
	pthread_mutex_lock(&test_sleepers);
	test_asserted = test_wake_count;
	pthread_mutex_unlock(&test_sleepers);
	test_until = n * unit;
}
static inline void
thread_block(__unused void *continuation)
{
	struct timespec t = test_when(test_until);

	pthread_mutex_lock(&test_sleepers);
	while (test_wake_count == test_asserted && pthread_cond_timedwait(&test_wakes, &test_sleepers, &t) != ETIMEDOUT) {
	}
	pthread_mutex_unlock(&test_sleepers);
}

typedef pthread_mutex_t lck_mtx_t;
#define LCK_GRP_DECLARE(v, n)   int v __unused
#ifdef PTHREAD_ERRORCHECK_MUTEX_INITIALIZER /* macOS's name for it */
#define LCK_MTX_DECLARE(v, g)   lck_mtx_t v = PTHREAD_ERRORCHECK_MUTEX_INITIALIZER
#else
#define LCK_MTX_DECLARE(v, g)   lck_mtx_t v = PTHREAD_ERRORCHECK_MUTEX_INITIALIZER_NP
#endif
static inline void lck_mtx_lock(lck_mtx_t *m) { if (pthread_mutex_lock(m) != 0) { abort(); } }
static inline void lck_mtx_unlock(lck_mtx_t *m) { if (pthread_mutex_unlock(m) != 0) { abort(); } }
static inline int
msleep(const void *event, lck_mtx_t *m, __unused int how, __unused const char *name, struct timespec *ts)
{
	uint64_t ns = ts != NULL ? (uint64_t)ts->tv_sec * NSEC_PER_SEC + (uint64_t)ts->tv_nsec : 1000 * NSEC_PER_SEC;

	assert_wait_timeout((event_t)(uintptr_t)event, 0, 1, ns);
	lck_mtx_unlock(m);
	thread_block(NULL);
	lck_mtx_lock(m);
	return 0;
}

/* ---- atomics ---- */
#define os_atomic_load(p, o)            __atomic_load_n(p, __ATOMIC_SEQ_CST)
#define os_atomic_store(p, v, o)        __atomic_store_n(p, v, __ATOMIC_SEQ_CST)
#define os_atomic_or(p, v, o)           ((void)__atomic_or_fetch(p, v, __ATOMIC_SEQ_CST))
#define os_atomic_xchg(p, v, o)         __atomic_exchange_n(p, v, __ATOMIC_SEQ_CST)

/* ---- memory and registers: the model's ---- */
vm_offset_t ml_io_map(vm_offset_t pa, vm_size_t size);
vm_offset_t ml_io_map_unmappable(vm_offset_t pa, vm_size_t size, unsigned flags);
void ml_io_unmap(vm_offset_t va, vm_size_t size);
uint32_t ml_io_read32(vm_offset_t va);
void ml_io_write32(vm_offset_t va, uint32_t v);
typedef int boolean_t;
boolean_t pmap_valid_address(uint64_t pa);
#define scnprintf       snprintf
kern_return_t gic_v3_spi_attach(uint32_t intid, bool edge, void (*handler)(void *, uint32_t), void *context);
void gic_v3_spi_detach(uint32_t intid);
void gic_v3_spi_mask(uint32_t intid);
void gic_v3_spi_unmask(uint32_t intid);
static inline void kfree_data(void *p, __unused size_t n) { free(p); }
static inline void *kalloc_data(size_t n, __unused int how) { return calloc(1, n); }
#define Z_WAITOK        0
static inline void read_random(void *p, unsigned n) { memset(p, 0x5a, n); }

#endif /* LGA_AOC_KERNEL_H */
