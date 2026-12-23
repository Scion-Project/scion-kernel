/* SPDX-License-Identifier: MIT-0 */
/*
 * The Pixel 10's GPU for programs: what drivers/gpu/pvr/user/hakios.pvr.cpp asks for, done over hakios.lga_gpu_clients.h
 * with a lock, a thread and the kernel's memory. What a connection may do and how a hang ends are the headers' to say;
 * here is only who runs when.
 *
 *   the lock      around everything the headers do. Held for as long as they take, which is short but when the firmware
 *                 has to be started again
 *   the thread    looks when the GPU's interrupt comes, or a millisecond later while there is work, and wakes whoever
 *                 waits. It sleeps when there is none. It is the one that began the GPU (hakios.lga_gpu_service.c)
 *   programs      send their jobs themselves, and sleep for whatever the thread sees
 *
 * The surfaces being drawn have a lock of their own, inside the other: the display asks for them every frame, and must
 * not stand still because the firmware is being started.
 *
 * tools/lga_gpu_device_test.c compiles this file as it is, over threads of the computer's. This code has not run on a phone.
 */

#include <stdint.h>
#include <kern/clock.h>
#include <kern/kern_types.h>
#include <kern/locks.h>
#include <kern/sched_prim.h>
#include <kern/thread.h>
#include <mach/mach_types.h>
#include <mach/vm_param.h>
#include <machine/atomic.h>
#include <sys/errno.h>
#include <vm/vm_kern.h>
#if __has_include(<vm/vm_kern_xnu.h>)   /* xnu-12377 (ios-27): kmem_alloc and its flags are declared here */
#include <vm/vm_kern_xnu.h>
#endif
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include "hakios.lga_gpu.h"
#include "hakios.lga_gpu_clients.h"
#include "hakios.lga_gpu_device.h"
#include "hakios.pvr_device.h"
#include "hakios.pvr_shown.h"

extern uint64_t kvtophys(vm_offset_t va);       /* pmap_paddr_t */
void FlushPoC_DcacheRegion(vm_offset_t va, size_t length);      /* osfmk/arm64/caches_asm.s */

#define CONNECTIONS_MOST        64u
#define IDLE_MS                 1000u           /* the interrupt ends it, or a program */
#define LOOK_MS                 1u
#define PATIENCE_MS             30000u          /* more than a job that hangs, the reset behind it and a restart take */

struct hakios_pvr_connection {
	struct pvr_client client;               /* first: ->gone() gets this */
	struct pvr_user_status *status;         /* NULL: the program's side is gone */
	bool closed, gone;
	struct pvr_client_memory memory[PVR_CLIENT_MEMORIES];
};

static LCK_GRP_DECLARE(device_group, "hakios.lga_gpu");
static LCK_MTX_DECLARE(lock, &device_group);
static LCK_MTX_DECLARE(shown_lock, &device_group);      /* inside `lock` */

static bool up;
static struct lga_gpu_clients all;
static struct hakios_pvr_memory *returned;      /* to be given back once the lock is free */
static struct pvr_shown shown;                  /* shown_lock's; its address is what those who ask for one sleep on */
static uint32_t connections;
_Static_assert(PVR_SHOWN_MOST >= PVR_SHOWN_EACH * CONNECTIONS_MOST, "no program needs to wait for another's surfaces");
static bool used;                               /* a program had the GPU, at any time */
static uint32_t looks;                          /* its address: what everybody else sleeps on */

/* -- the kernel's own pages for the GPU -- */

/* They stay mapped here and cached. Nothing here touches them again, so once written out no line of them is dirty */
static bool
pages_take(void *ctx __unused, struct pvr_pages *p, uint32_t pages)
{
	const vm_size_t bytes = (vm_size_t)pages * PVR_POOL_PAGE;
	vm_offset_t va;

	if ((bytes & PAGE_MASK) != 0 || kmem_alloc(kernel_map, &va, bytes, KMA_KOBJECT | KMA_ZERO | KMA_DATA, VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS) {
		return false;
	}
	FlushPoC_DcacheRegion(va, bytes);
	*p = (struct pvr_pages){ (void *)va, pages };
	return true;
}

static uint64_t
pages_address(void *ctx __unused, const struct pvr_pages *p, uint32_t page)
{
	return kvtophys((vm_offset_t)p->owner + (vm_offset_t)page * PVR_POOL_PAGE);
}

static void
pages_give(void *ctx __unused, struct pvr_pages *p)
{
	kmem_free(kernel_map, (vm_offset_t)p->owner, (vm_size_t)p->pages * PVR_POOL_PAGE);
	*p = (struct pvr_pages){ NULL, 0 };
}

const struct pvr_pages_io hakios_lga_gpu_pages = { pages_take, pages_address, pages_give, NULL };

struct pvr_client_memory *
hakios_lga_gpu_handles(void)
{
	vm_offset_t va;

	return kmem_alloc(kernel_map, &va, round_page(PVR_CLIENT_MEMORIES * sizeof(struct pvr_client_memory)), KMA_KOBJECT | KMA_ZERO,
	    VM_KERN_MEMORY_IOKIT) == KERN_SUCCESS ? (struct pvr_client_memory *)va : NULL;
}

/* -- asked for by the headers, with the lock held -- */

static uint64_t
memory_where(void *ctx __unused, void *owner, uint64_t off, uint64_t *len)
{
	struct hakios_pvr_memory *m = owner;

	return m->where(m, off, len);
}

static void
memory_back(void *ctx __unused, void *owner)
{
	struct hakios_pvr_memory *m = owner;

	m->next = returned;
	returned = m;
}

static void
connection_free(struct hakios_pvr_connection *c)
{
	connections--;
	kmem_free(kernel_map, (vm_offset_t)c, round_page(sizeof(*c)));
}

static void
client_gone(void *ctx __unused, struct pvr_client *client)
{
	struct hakios_pvr_connection *c = (struct hakios_pvr_connection *)client;

	_Static_assert(offsetof(struct hakios_pvr_connection, client) == 0, "one is the other");
	lck_mtx_lock(&shown_lock);
	if (pvr_shown_look(&shown, c, NULL)) {
		thread_wakeup((event_t)&shown);
	}
	lck_mtx_unlock(&shown_lock);
	c->gone = true;
	if (c->status == NULL) {
		connection_free(c);
	}
}

static const struct lga_gpu_clients_io io = {
	{ pages_take, pages_address, pages_give, NULL }, { memory_where, memory_back, NULL }, client_gone, NULL,
};

/* -- */

/* and what came back meanwhile given to whom it belongs */
static void
unlock(void)
{
	struct hakios_pvr_memory *m = returned;

	returned = NULL;
	lck_mtx_unlock(&lock);
	while (m != NULL) {
		struct hakios_pvr_memory *next = m->next;
		m->back(m);
		m = next;
	}
}

static bool
job_over(const void *who, uint64_t job)
{
	return pvr_client_job(&((const struct hakios_pvr_connection *)who)->client, job) != PVR_USER_NOT_YET;
}

/* how many surfaces are being drawn by others, in the page of each. Both locks are held */
static void
tell_shown(void)
{
	for (struct pvr_client *one = all.first; one != NULL; one = one->next) {
		const struct hakios_pvr_connection *c = (const struct hakios_pvr_connection *)one;
		if (c->status != NULL) {
			os_atomic_store(&c->status->drawing, pvr_shown_others(&shown, c), release);
		}
	}
}

/* what programs see of it: the page of each, and everybody that sleeps told to look */
static void
tell(void)
{
	bool went = false;

	lck_mtx_lock(&shown_lock);
	for (struct pvr_client *one = all.first; one != NULL; one = one->next) {
		const struct hakios_pvr_connection *c = (const struct hakios_pvr_connection *)one;
		went |= pvr_shown_look(&shown, c, job_over);
		if (c->status == NULL) {
			continue;
		}
		/* who sees that a job is over sees whether one failed */
		os_atomic_store(&c->status->failed, one->line[0].failed + one->line[1].failed, relaxed);
		for (uint32_t i = 0; i < PVR_USER_QUEUES; i++) {
			os_atomic_store(&c->status->over[i], one->line[i].over, release);
		}
	}
	tell_shown();
	if (went) {
		thread_wakeup((event_t)&shown);
	}
	lck_mtx_unlock(&shown_lock);
	thread_wakeup((event_t)&looks);
}

/* one step, and how long to rest behind it */
static uint32_t
step(void)
{
	bool busy;

	lck_mtx_lock(&lock);
	busy = lga_gpu_clients_look(&all);
	tell();
	unlock();
	return busy ? LOOK_MS : IDLE_MS;
}

void
hakios_lga_gpu_device(struct lga_gpu_work *work)
{
	lck_mtx_lock(&lock);
	lga_gpu_clients_init(&all, work, &io);
	up = true;
	unlock();
	hakios_pvr_publish();
	for (;;) {
		hakios_lga_gpu_sleep(step());
	}
}

static uint64_t
deadline_in(uint64_t ns)
{
	uint64_t t = 0, now = mach_absolute_time();

	nanoseconds_to_absolutetime(ns, &t);
	return t > UINT64_MAX - now ? UINT64_MAX : now + t;
}

/* asleep without the lock until the thread has looked. 0: worth another try */
static int
looked(uint64_t deadline)
{
	switch (lck_mtx_sleep_deadline(&lock, LCK_SLEEP_DEFAULT, (event_t)&looks, THREAD_ABORTSAFE, deadline)) {
	case THREAD_AWAKENED:
	case THREAD_RESTART:
		return 0;
	case THREAD_TIMED_OUT:
		return ETIMEDOUT;
	default:
		return EINTR;
	}
}

static int
answer(int why)
{
	return why == 0 ? 0 : why == PVR_CLIENT_BAD ? EINVAL : why == PVR_CLIENT_NO_ROOM ? ENOMEM : why == PVR_CLIENT_LATER ? EAGAIN : ENODEV;
}

void
hakios_pvr_info(struct pvr_user_info *info)
{
	*info = (struct pvr_user_info){ .version = PVR_USER_VERSION, .page = PVR_PAGES_BYTES, .core = { 71, 2, 2448, 1212 },
		.memory_most = PVR_CLIENT_BYTES_MOST };
}

int
hakios_pvr_open(struct pvr_user_status *status, struct hakios_pvr_connection **out)
{
	struct hakios_pvr_connection *c;
	vm_offset_t va;
	int why;

	*out = NULL;
	if (kmem_alloc(kernel_map, &va, round_page(sizeof(*c)), KMA_KOBJECT | KMA_ZERO, VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS) {
		return ENOMEM;
	}
	c = (struct hakios_pvr_connection *)va;
	lck_mtx_lock(&lock);
	c->status = status;
	connections++;
	why = !up ? PVR_CLIENT_ENDED : connections > CONNECTIONS_MOST ? PVR_CLIENT_NO_ROOM :
	    lga_gpu_clients_open(&all, &c->client, c->memory, false);
	if (why == 0) {
		lck_mtx_lock(&shown_lock);
		tell_shown();
		lck_mtx_unlock(&shown_lock);
		os_atomic_store(&used, true, release);
		*out = c;
	} else {
		connection_free(c);
	}
	unlock();
	return answer(why);
}

void
hakios_pvr_close(struct hakios_pvr_connection *c)
{
	lck_mtx_lock(&lock);
	if (!c->closed) {
		c->closed = true;
		lga_gpu_clients_end(&all, &c->client);
	}
	unlock();
	hakios_lga_gpu_wake();                          /* the thread looks, and wakes who waits for its jobs */
}

void
hakios_pvr_drop(struct hakios_pvr_connection *c)
{
	lck_mtx_lock(&lock);
	c->status = NULL;
	if (c->gone) {
		connection_free(c);
	}
	unlock();
}

int
hakios_pvr_add(struct hakios_pvr_connection *c, uint32_t heap, uint64_t size, bool read_only, struct hakios_pvr_memory *m, uint32_t *handle,
    uint64_t *gpu)
{
	int why = PVR_CLIENT_ENDED;

	*handle = 0;
	lck_mtx_lock(&lock);
	if (!c->closed) {
		why = pvr_client_add(&c->client, heap, size, read_only, m, handle);
	}
	if (*handle == 0) {
		memory_back(NULL, m);
	} else if (why == 0) {
		*gpu = c->client.memory[*handle - 1].at.range.va;
	} else {
		*handle = 0;                            /* on its way back already */
	}
	unlock();
	hakios_lga_gpu_wake();                          /* the firmware is told now, not when the first job needs it */
	return answer(why);
}

int
hakios_pvr_free(struct hakios_pvr_connection *c, uint32_t handle)
{
	int why = PVR_CLIENT_ENDED;

	lck_mtx_lock(&lock);
	if (!c->closed) {
		why = pvr_client_free(&c->client, handle);
	}
	unlock();
	hakios_lga_gpu_wake();
	return answer(why);
}

struct hakios_pvr_memory *
hakios_pvr_keep(struct hakios_pvr_connection *c, uint32_t handle, void (*keep)(struct hakios_pvr_memory *m))
{
	struct pvr_client_memory *held;
	struct hakios_pvr_memory *m;

	lck_mtx_lock(&lock);
	held = c->closed ? NULL : pvr_client_held(&c->client, handle);
	m = held != NULL ? held->owner : NULL;
	if (m != NULL) {
		keep(m);
	}
	unlock();
	return m;
}

int
hakios_pvr_submit(struct hakios_pvr_connection *c, struct pvr_user_job *job)
{
	const uint64_t deadline = deadline_in(PATIENCE_MS * NSEC_PER_MSEC);
	int why, slept = 0;
	bool first = true;

	lck_mtx_lock(&lock);
	for (;;) {
		why = c->closed ? PVR_CLIENT_ENDED : lga_gpu_clients_submit(&all, &c->client, job);
		if (first || why == 0) {
			hakios_lga_gpu_wake();          /* not every time: the two would keep each other awake */
		}
		first = false;
		if (why != PVR_CLIENT_LATER || slept != 0) {
			break;
		}
		slept = looked(deadline);
	}
	unlock();
	return why == PVR_CLIENT_LATER ? slept : answer(why);
}

int
hakios_pvr_wait(struct hakios_pvr_connection *c, struct pvr_user_wait *wait)
{
	const uint64_t deadline = deadline_in(wait->ns);
	int state, slept = wait->ns == 0 ? ETIMEDOUT : 0;

	lck_mtx_lock(&lock);
	for (;;) {
		state = c->closed ? PVR_CLIENT_ENDED : pvr_client_job(&c->client, wait->job);
		if (state != PVR_USER_NOT_YET || slept != 0) {
			break;
		}
		slept = looked(deadline);
	}
	unlock();
	if (state < 0) {
		return answer(state);
	}
	wait->state = (uint32_t)state;
	return state == PVR_USER_NOT_YET && slept == EINTR ? EINTR : 0;
}

/* is the surface in memory of this connection's. With the lock held */
static bool
has_surface(const struct hakios_pvr_connection *c, uint32_t surface)
{
	uint32_t left = c->client.held;

	for (uint32_t i = 0; i < PVR_CLIENT_MEMORIES && left != 0 && surface != 0; i++) {
		if (c->memory[i].state == PVR_MEMORY_HELD) {
			if (((const struct hakios_pvr_memory *)c->memory[i].owner)->surface == surface) {
				return true;
			}
			left--;
		}
	}
	return false;
}

int
hakios_pvr_written(struct hakios_pvr_connection *c, const struct pvr_user_written *written)
{
	const uint64_t deadline = deadline_in(PATIENCE_MS * NSEC_PER_MSEC);
	int state, slept = 0;
	bool added = false;

	lck_mtx_lock(&lock);
	for (;;) {
		state = c->closed ? PVR_CLIENT_ENDED : !has_surface(c, written->surface) ? PVR_CLIENT_BAD :
		    pvr_client_job(&c->client, written->job);
		if (state == PVR_USER_NOT_YET) {
			lck_mtx_lock(&shown_lock);
			added = pvr_shown_add(&shown, c, written->job, written->surface);
			tell_shown();
			lck_mtx_unlock(&shown_lock);
		}
		if (state != PVR_USER_NOT_YET || added || slept != 0) {
			break;
		}
		slept = looked(deadline);
	}
	unlock();
	return state < 0 ? answer(state) : state == PVR_USER_NOT_YET && !added ? slept : 0;
}

bool
hakios_pvr_used(void)
{
	return os_atomic_load(&used, acquire);
}

bool
hakios_pvr_drawn(const struct hakios_pvr_connection *c, uint32_t surface, uint64_t ns)
{
	const uint64_t deadline = ns == 0 ? 0 : deadline_in(ns);
	bool drawn;

	lck_mtx_lock(&shown_lock);
	while (!(drawn = pvr_shown_drawn(&shown, c, surface)) && ns != 0) {
		if (lck_mtx_sleep_deadline(&shown_lock, LCK_SLEEP_DEFAULT, (event_t)&shown, THREAD_ABORTSAFE, deadline) != THREAD_AWAKENED) {
			drawn = pvr_shown_drawn(&shown, c, surface);
			break;
		}
	}
	lck_mtx_unlock(&shown_lock);
	return drawn;
}
