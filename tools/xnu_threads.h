/* SPDX-License-Identifier: MIT-0 */
/*
 * As much of XNU's locks, sleeping threads and kernel memory as a driver's file needs to be compiled and run as it is on
 * a computer, over POSIX threads. Written from what the functions are documented to do. The script that builds a test puts
 * headers with XNU's names into a folder that all include this one.
 *
 * Sleeping is by event, as there: a thread_wakeup() reaches only who already waits. One lock is behind all events here, so
 * a wake-up between giving a mutex back and falling asleep cannot be missed, which XNU promises too.
 */
#ifndef XNU_THREADS_H
#define XNU_THREADS_H

#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#undef __unused                  /* a Mac has one */
#define __unused                __attribute__((unused))
#define NSEC_PER_MSEC           1000000ull
#undef PAGE_MASK
#define PAGE_MASK               0x3fffull
#define round_page(x)           (((x) + PAGE_MASK) & ~PAGE_MASK)

typedef const void *event_t;
typedef uintptr_t vm_offset_t, vm_size_t;
typedef int kern_return_t, wait_result_t;
#define KERN_SUCCESS            0

#define os_atomic_store(p, v, order)    __atomic_store_n(p, v, __ATOMIC_RELEASE)
#define os_atomic_load(p, order)        __atomic_load_n(p, __ATOMIC_ACQUIRE)

/* -- time: nanoseconds -- */

static inline uint64_t
mach_absolute_time(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec;
}

static inline void nanoseconds_to_absolutetime(uint64_t ns, uint64_t *t) { *t = ns; }

/* -- locks and events -- */

typedef struct { pthread_mutex_t m; _Atomic(uintptr_t) owner; } lck_mtx_t;         /* owner: 0 when free */
typedef int lck_grp_t;
#define LCK_GRP_DECLARE(name, text)     __unused lck_grp_t name
#define LCK_MTX_DECLARE(name, group)    lck_mtx_t name = { .m = PTHREAD_MUTEX_INITIALIZER }
enum { THREAD_AWAKENED, THREAD_TIMED_OUT, THREAD_INTERRUPTED, THREAD_RESTART };
enum { THREAD_UNINT, THREAD_ABORTSAFE };
enum { LCK_SLEEP_DEFAULT };

static struct {
	pthread_mutex_t m;
	pthread_cond_t c;
	struct { event_t event; uint64_t ticket; } waits[64];
	uint64_t ticket;
	atomic_bool abort;                      /* every thread that may be is told to die */
} xnu = { .m = PTHREAD_MUTEX_INITIALIZER, .c = PTHREAD_COND_INITIALIZER };

static inline bool lck_mine(lck_mtx_t *l) { return atomic_load_explicit(&l->owner, memory_order_relaxed) == (uintptr_t)pthread_self(); }

/* taken twice, or given back by who has it not: the kernel would stop */
static inline void
lck_mtx_lock(lck_mtx_t *l)
{
	if (lck_mine(l)) abort();
	pthread_mutex_lock(&l->m);
	atomic_store_explicit(&l->owner, (uintptr_t)pthread_self(), memory_order_relaxed);
}

static inline void
lck_mtx_unlock(lck_mtx_t *l)
{
	if (!lck_mine(l)) abort();
	atomic_store_explicit(&l->owner, 0, memory_order_relaxed);
	pthread_mutex_unlock(&l->m);
}

static inline void
thread_wakeup(event_t event)
{
	pthread_mutex_lock(&xnu.m);
	for (int i = 0; i < 64; i++) if (xnu.waits[i].event == event) xnu.waits[i].event = NULL;
	pthread_cond_broadcast(&xnu.c);
	pthread_mutex_unlock(&xnu.m);
}

static inline wait_result_t
lck_mtx_sleep_deadline(lck_mtx_t *l, int how __unused, event_t event, int may_die, uint64_t deadline)
{
	wait_result_t why = THREAD_AWAKENED;
	int at = 0;

	pthread_mutex_lock(&xnu.m);
	while (at < 64 && xnu.waits[at].ticket != 0) at++;
	if (at == 64) abort();
	xnu.waits[at].event = event;
	xnu.waits[at].ticket = ++xnu.ticket;
	lck_mtx_unlock(l);
	while (xnu.waits[at].event != NULL) {
		const uint64_t now = mach_absolute_time();
		struct timespec t;
		if (may_die == THREAD_ABORTSAFE && atomic_load(&xnu.abort)) { why = THREAD_INTERRUPTED; break; }
		if (now >= deadline) { why = THREAD_TIMED_OUT; break; }
		clock_gettime(CLOCK_REALTIME, &t);
		t.tv_nsec += (long)(deadline - now < 1000000 ? deadline - now : 1000000);
		if (t.tv_nsec >= 1000000000) { t.tv_nsec -= 1000000000; t.tv_sec++; }
		pthread_cond_timedwait(&xnu.c, &xnu.m, &t);
	}
	xnu.waits[at].event = NULL;
	xnu.waits[at].ticket = 0;
	pthread_mutex_unlock(&xnu.m);
	lck_mtx_lock(l);
	return why;
}

/* -- the kernel's memory: never the same twice, and what is given back cannot be touched -- */

#define XNU_ARENA               0x100000000ull
#define XNU_PA                  0x880000000ull
enum { KMA_KOBJECT = 1, KMA_ZERO = 2, KMA_DATA = 4, VM_KERN_MEMORY_IOKIT = 0 };
static int kernel_map;
static struct {
	pthread_mutex_t m;
	char *base;
	uint64_t next, out;
	uint32_t pieces, flushed_wrong;
	bool none;
} arena = { .m = PTHREAD_MUTEX_INITIALIZER };

static inline kern_return_t
kmem_alloc(int map __unused, vm_offset_t *va, vm_size_t size, int flags, int tag __unused)
{
	kern_return_t kr = 1;

	if ((size & PAGE_MASK) != 0 || size == 0 || !(flags & KMA_ZERO)) abort();
	pthread_mutex_lock(&arena.m);
	if (arena.base == NULL) {
		arena.base = mmap(NULL, XNU_ARENA, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
		if (arena.base == MAP_FAILED) abort();
	}
	if (!arena.none && arena.next + size <= XNU_ARENA) {
		if (mprotect(arena.base + arena.next, size, PROT_READ | PROT_WRITE) != 0) abort();
		*va = (vm_offset_t)arena.base + arena.next;
		arena.next += size;
		arena.out += size;
		arena.pieces++;
		kr = KERN_SUCCESS;
	}
	pthread_mutex_unlock(&arena.m);
	return kr;
}

static inline void
kmem_free(int map __unused, vm_offset_t va, vm_size_t size)
{
	if ((size & PAGE_MASK) != 0) abort();
	pthread_mutex_lock(&arena.m);
	arena.out -= size;
	arena.pieces--;
	madvise((void *)va, size, MADV_DONTNEED);
	if (mprotect((void *)va, size, PROT_NONE) != 0) abort();
	pthread_mutex_unlock(&arena.m);
}

uint64_t kvtophys(vm_offset_t va);
uint64_t kvtophys(vm_offset_t va) { return XNU_PA + (va - (vm_offset_t)arena.base); }
void FlushPoC_DcacheRegion(vm_offset_t va, size_t length);

#define say(...)                ((void)0)

#endif
