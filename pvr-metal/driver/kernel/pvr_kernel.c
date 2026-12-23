/* SPDX-License-Identifier: MIT-0 */
/*
 * What the process has of the kernel: memory by its GPU address, jobs, and the page that says which are over.
 *
 * Memory of the kernel's is mapped without a cache, so there is nothing to do for it but to have the writes out before a
 * job. The caller's own pages are cached as they were, and native-metal says before and behind the GPU's use which bytes
 * of them matter (mm_gpu.sync_by_caller).
 */
#include "pvr_kernel.h"

#include "mm_log.h"
#include "pvr_stats.h"
#include "pvr_submit.h"

#include <pthread.h>
#include <stdlib.h>
#include <string.h>

struct pvr_kernel_memory {
	uint64_t gpu, size;
	void *cpu;                      /* our mapping; NULL: the caller's own pages */
	uint32_t handle;
	unsigned kind;                  /* MM_BO_KIND_ */
};

struct pvr_kernel {
	struct pvr_gpu gpu;
	struct pvr_service service;
	const struct pvr_user_status *status;
	uint64_t page;                  /* bytes */
	pthread_mutex_t lock;           /* of what follows */
	struct pvr_kernel_memory *memory;       /* by address */
	unsigned n, room;
	struct mm_gpu_stats stats;
};

static bool
pvr_kernel_call(struct pvr_kernel *k, enum pvr_user_call call, void *arg, size_t bytes, const char *what)
{
	const uint32_t why = k->service.ops->call(k->service.ctx, call, arg, bytes);

	if (why != 0) {
		mm_set_error(MM_DRIVER ": the kernel refused %s: %#x", what, why);
	}
	return why == 0;
}

/* -- memory -- */

/* the first one that ends behind `gpu`. The lock is held */
static unsigned
pvr_kernel_at(const struct pvr_kernel *k, uint64_t gpu)
{
	unsigned low = 0, high = k->n;

	while (low < high) {
		const unsigned middle = low + (high - low) / 2;

		if (k->memory[middle].gpu + k->memory[middle].size <= gpu) {
			low = middle + 1;
		} else {
			high = middle;
		}
	}
	return low;
}

static bool
pvr_kernel_add(struct pvr_kernel *k, struct pvr_kernel_memory m, const char *name)
{
	bool there;
	unsigned at;

	pthread_mutex_lock(&k->lock);
	if (k->n == k->room) {
		const unsigned room = k->room != 0 ? 2 * k->room : 64;
		struct pvr_kernel_memory *more = realloc(k->memory, room * sizeof(*more));

		k->memory = more != NULL ? more : k->memory;
		k->room = more != NULL ? room : k->room;
	}
	if ((there = k->n < k->room)) {
		at = pvr_kernel_at(k, m.gpu);
		memmove(&k->memory[at + 1], &k->memory[at], (k->n++ - at) * sizeof(m));
		m.kind = pvr_stats_new(&k->stats, name, m.cpu == NULL, m.size);
		k->memory[at] = m;
	}
	pthread_mutex_unlock(&k->lock);
	if (!there) {
		mm_set_error(MM_DRIVER ": out of memory");
	}
	return there;
}

static void
pvr_kernel_give_back(struct pvr_kernel *k, const struct pvr_kernel_memory *m)
{
	struct pvr_user_handle gone = { .handle = m->handle };

	if (m->cpu != NULL) {
		k->service.ops->unmap(k->service.ctx, m->handle, m->cpu);
	}
	(void)k->service.ops->call(k->service.ctx, PVR_USER_FREE, &gone, sizeof(gone));
}

/* `bytes` rounded up to pages; 0: there is no such number, or it was 0 */
static uint64_t
pvr_kernel_pages(const struct pvr_kernel *k, uint64_t bytes)
{
	return bytes > UINT64_MAX - k->page ? 0 : (bytes + k->page - 1) & ~(k->page - 1);
}

static bool
pvr_kernel_heap_new(void *impl, enum pvr_user_heap heap, uint64_t bytes, const char *name, struct mm_bo *out)
{
	struct pvr_kernel *k = impl;
	/* what is not a buffer, an image or the like is only read by the core */
	struct pvr_user_memory is = { .size = pvr_kernel_pages(k, bytes), .heap = heap, .flags = heap != PVR_USER_GENERAL ? PVR_USER_READ_ONLY : 0 };
	struct pvr_kernel_memory m;

	if (is.size == 0) {
		mm_set_error(MM_DRIVER ": memory of %llu bytes", (unsigned long long)bytes);
		return false;
	}
	if (!pvr_kernel_call(k, PVR_USER_MEMORY, &is, sizeof(is), name != NULL ? name : "memory")) {
		return false;
	}
	m = (struct pvr_kernel_memory){ .gpu = is.gpu, .size = is.size, .handle = is.handle, .cpu = k->service.ops->map(k->service.ctx, is.handle) };
	if (m.cpu == NULL) {
		mm_set_error(MM_DRIVER ": %llu bytes of the GPU's memory cannot be mapped", (unsigned long long)is.size);
	}
	if (m.cpu == NULL || !pvr_kernel_add(k, m, name)) {
		pvr_kernel_give_back(k, &m);
		return false;
	}
	*out = (struct mm_bo){ .cpu = m.cpu, .gpu = m.gpu, .size = m.size, .exec = heap == PVR_USER_SHADERS, .name = name };
	return true;
}

static bool
pvr_kernel_new_memory(void *impl, uint64_t size, bool exec, const char *name, struct mm_bo *out)
{
	return pvr_kernel_heap_new(impl, exec ? PVR_USER_SHADERS : PVR_USER_GENERAL, size, name, out);
}

/* whole pages go to the GPU, whatever part of them it is */
static bool
pvr_kernel_import(void *impl, void *cpu, uint64_t size, const char *name, struct mm_bo *out)
{
	struct pvr_kernel *k = impl;
	const uint64_t inside = (uintptr_t)cpu & (k->page - 1);
	struct pvr_user_memory is = { .pages = (uintptr_t)cpu - inside, .heap = PVR_USER_GENERAL, .flags = PVR_USER_OWN_PAGES };
	struct pvr_kernel_memory m;

	is.size = size != 0 && size <= UINT64_MAX - inside ? pvr_kernel_pages(k, inside + size) : 0;
	if (cpu == NULL || is.size == 0) {
		mm_set_error(MM_DRIVER ": %llu bytes of the caller's memory", (unsigned long long)size);
		return false;
	}
	if (!pvr_kernel_call(k, PVR_USER_MEMORY, &is, sizeof(is), "the caller's memory")) {
		return false;
	}
	m = (struct pvr_kernel_memory){ .gpu = is.gpu, .size = is.size, .handle = is.handle };
	if (!pvr_kernel_add(k, m, name)) {
		pvr_kernel_give_back(k, &m);
		return false;
	}
	*out = (struct mm_bo){ .cpu = cpu, .gpu = is.gpu + inside, .size = size, .imported = true, .name = name };
	return true;
}

static void
pvr_kernel_free(void *impl, struct mm_bo *bo)
{
	struct pvr_kernel *k = impl;
	struct pvr_kernel_memory gone;
	unsigned at;

	pthread_mutex_lock(&k->lock);
	at = pvr_kernel_at(k, bo->gpu);
	if (at == k->n || k->memory[at].gpu > bo->gpu) {
		abort();                /* given back twice */
	}
	gone = k->memory[at];
	memmove(&k->memory[at], &k->memory[at + 1], (--k->n - at) * sizeof(gone));
	pvr_stats_gone(&k->stats, gone.kind, gone.size);
	pthread_mutex_unlock(&k->lock);
	pvr_kernel_give_back(k, &gone);
	*bo = (struct mm_bo){ 0 };
}

/* the next piece of the caller's own memory from *from on that is in front of `to`; *from is behind it then */
static bool
pvr_kernel_piece(struct pvr_kernel *k, uint64_t *from, uint64_t to, struct pvr_user_sync *piece)
{
	bool found = false;

	pthread_mutex_lock(&k->lock);
	for (unsigned at = pvr_kernel_at(k, *from); !found && *from < to && at < k->n && k->memory[at].gpu < to; at++) {
		const struct pvr_kernel_memory *m = &k->memory[at];

		if (m->cpu == NULL) {
			const uint64_t first = *from > m->gpu ? *from : m->gpu, end = m->gpu + m->size < to ? m->gpu + m->size : to;

			*piece = (struct pvr_user_sync){ .handle = m->handle, .offset = first - m->gpu, .size = end - first };
			*from = end;
			k->stats.host_syncs++;
			k->stats.host_sync_bytes += end - first;
			found = true;
		}
	}
	pthread_mutex_unlock(&k->lock);
	return found;
}

/* one that goes meanwhile is not synced: the kernel knows its handle no more */
static void
pvr_kernel_sync(void *impl, const struct mm_range *ranges, unsigned n)
{
	static const struct mm_range all = { .gpu = 0, .size = UINT64_MAX };
	struct pvr_kernel *k = impl;

	n = ranges != NULL ? n : 1;
	ranges = ranges != NULL ? ranges : &all;
	for (unsigned i = 0; i < n; i++) {
		uint64_t from = ranges[i].gpu;
		struct pvr_user_sync piece;

		while (pvr_kernel_piece(k, &from, ranges[i].gpu + ranges[i].size, &piece)) {
			(void)k->service.ops->call(k->service.ctx, PVR_USER_SYNC, &piece, sizeof(piece));
		}
	}
}

/* -- jobs -- */

static bool
pvr_kernel_kick(void *impl, struct pvr_user_job *job)
{
	struct pvr_kernel *k = impl;

	mm_pass_barrier();
	pthread_mutex_lock(&k->lock);
	k->stats.submits++;
	pthread_mutex_unlock(&k->lock);
	return pvr_kernel_call(k, PVR_USER_SUBMIT, job, sizeof(*job), job->queue == PVR_USER_PICTURES ? "a picture" : "a compute job");
}

static bool
pvr_kernel_wait(void *impl, uint64_t number, uint64_t ns, uint32_t *state)
{
	struct pvr_user_wait wait = { .job = number, .ns = ns };
	struct pvr_kernel *k = impl;

	pthread_mutex_lock(&k->lock);
	k->stats.waits++;
	pthread_mutex_unlock(&k->lock);
	if (!pvr_kernel_call(k, PVR_USER_WAIT, &wait, sizeof(wait), "a wait")) {
		return false;
	}
	*state = wait.state;
	return true;
}

/* what the GPU wrote before is seen by whoever reads behind these */
static uint64_t
pvr_kernel_over(void *impl, enum pvr_user_queue queue)
{
	return __atomic_load_n(&((struct pvr_kernel *)impl)->status->over[queue], __ATOMIC_ACQUIRE);
}

static uint64_t
pvr_kernel_failures(void *impl)
{
	return __atomic_load_n(&((struct pvr_kernel *)impl)->status->failed, __ATOMIC_ACQUIRE);
}

/* -- itself -- */

static void
pvr_kernel_stats(void *impl, struct mm_gpu_stats *out)
{
	struct pvr_kernel *k = impl;

	pthread_mutex_lock(&k->lock);
	*out = k->stats;
	pthread_mutex_unlock(&k->lock);
}

static void
pvr_kernel_close(void *impl)
{
	struct pvr_kernel *k = impl;

	while (k->n != 0) {
		pvr_kernel_give_back(k, &k->memory[--k->n]);
	}
	if (k->status != NULL) {
		k->service.ops->unmap(k->service.ctx, PVR_USER_STATUS_TYPE, (void *)(uintptr_t)k->status);
	}
	k->service.ops->close(k->service.ctx);
	pvr_hazards_end(&k->gpu.hazards);
	pthread_mutex_destroy(&k->lock);
	free(k->memory);
	free(k);
}

/* the interface both sides were made for, and the core the compiler's shaders are for */
static bool
pvr_kernel_known(struct pvr_kernel *k)
{
	static const uint32_t core[] = { 71, 2, 2448, 1212 };
	struct pvr_user_info info = { .version = PVR_USER_VERSION };

	if (!pvr_kernel_call(k, PVR_USER_INFO, &info, sizeof(info), "to say what it is")) {
		return false;
	}
	if (info.version != PVR_USER_VERSION || info.page == 0 || (info.page & (info.page - 1)) != 0) {
		mm_set_error(MM_DRIVER ": the kernel's version %u, pages of %u bytes", info.version, info.page);
		return false;
	}
	if (memcmp(info.core, core, sizeof(core)) != 0) {
		mm_set_error(MM_DRIVER ": not supported: the core %u.%u.%u.%u", info.core[0], info.core[1], info.core[2], info.core[3]);
		return false;
	}
	k->page = info.page;
	k->status = k->service.ops->map(k->service.ctx, PVR_USER_STATUS_TYPE);
	if (k->status == NULL) {
		mm_set_error(MM_DRIVER ": the kernel does not say which jobs are over");
	}
	return k->status != NULL;
}

struct mm_gpu *
pvr_kernel_open(struct pvr_service service)
{
	static const struct mm_gpu_ops common = { .bo_new = pvr_kernel_new_memory, .bo_import = pvr_kernel_import, .bo_free = pvr_kernel_free,
		.submit = pvr_submit, .wait = pvr_submit_wait, .sync = pvr_kernel_sync };
	static const struct pvr_gpu_ops own = { .heap_new = pvr_kernel_heap_new, .kick = pvr_kernel_kick, .wait = pvr_kernel_wait,
		.over = pvr_kernel_over, .failures = pvr_kernel_failures, .stats = pvr_kernel_stats, .close = pvr_kernel_close };
	struct pvr_kernel *k = calloc(1, sizeof(*k));

	if (k == NULL) {
		mm_set_error(MM_DRIVER ": out of memory");
		service.ops->close(service.ctx);
		return NULL;
	}
	k->service = service;
	k->gpu.gpu = (struct mm_gpu){ .ops = &common, .impl = k, .sync_by_caller = true };
	k->gpu.ops = &own;
	pthread_mutex_init(&k->lock, NULL);
	pvr_hazards_begin(&k->gpu.hazards);
	if (!pvr_kernel_known(k)) {
		pvr_kernel_close(k);
		return NULL;
	}
	return &k->gpu.gpu;
}
