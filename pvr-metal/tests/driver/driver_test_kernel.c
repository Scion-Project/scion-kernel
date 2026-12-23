/* SPDX-License-Identifier: MIT-0 */
/*
 * The driver's side of the kernel's interface (driver/kernel), against a kernel of the test's own that is as strict as
 * hakios.pvr_user.h allows: it knows its handles, wants whole pages, and counts what it has not been given back.
 */
#include "driver_test.h"

#include "mm_image.h"
#include "mm_log.h"
#include "pvr_kernel.h"

#include <stdlib.h>
#include <string.h>

#define STAND_PAGE      0x4000u
#define STAND_HANDLES   256u
#define STAND_WHY       0xe00002bcu     /* kIOReturnError */

struct stand_memory {
	struct pvr_user_memory is;
	uint8_t *cpu;                   /* the kernel's own; NULL: the program's pages */
	bool used, mapped;
};

struct stand {
	struct pvr_user_info info;
	struct pvr_user_status status;
	struct stand_memory memory[STAND_HANDLES];      /* handle n is at n - 1 */
	struct pvr_user_sync synced[8];
	struct pvr_user_job job;
	struct pvr_user_wait wait;
	struct pvr_user_written written[4];
	struct pvr_user_drawn drawn[8];
	uint32_t busy;                                  /* a surface somebody else does not get done */
	uint64_t next;                                  /* a heap's addresses, from its start on */
	unsigned syncs, writes, asks, wrong, closed;
	bool no_status, no_map, status_mapped;
	enum pvr_user_call refuses;                     /* 0: nothing */
};

static struct stand_memory *
stand_memory(struct stand *k, uint32_t handle)
{
	return handle - 1 < STAND_HANDLES && k->memory[handle - 1].used ? &k->memory[handle - 1] : NULL;
}

static uint32_t
stand_new(struct stand *k, struct pvr_user_memory *is)
{
	static const uint64_t base[PVR_USER_HEAPS] = { PVR_HEAP_GENERAL_BASE, PVR_HEAP_PDS_BASE, PVR_HEAP_USC_BASE, PVR_HEAP_LISTS_BASE,
		PVR_HEAP_RECORDS_BASE, PVR_HEAP_STATES_BASE };
	const bool own = (is->flags & PVR_USER_OWN_PAGES) != 0;
	uint32_t n = 0;

	if (is->heap >= PVR_USER_HEAPS || is->size == 0 || is->size % STAND_PAGE != 0 || own != (is->pages != 0) || is->pages % STAND_PAGE != 0 ||
	    (own && is->heap != PVR_USER_GENERAL)) {
		return STAND_WHY;
	}
	while (n < STAND_HANDLES && k->memory[n].used) {
		n++;
	}
	if (n == STAND_HANDLES) {
		return STAND_WHY;
	}
	is->handle = n + 1;
	is->gpu = base[is->heap] + k->next;
	k->next += is->size + STAND_PAGE;
	k->memory[n] = (struct stand_memory){ .is = *is, .cpu = own ? NULL : calloc(1, is->size), .used = true };
	return 0;
}

static uint32_t
stand_free(struct stand *k, uint32_t handle)
{
	struct stand_memory *m = stand_memory(k, handle);

	if (m == NULL || m->mapped) {
		k->wrong++;
		return STAND_WHY;
	}
	free(m->cpu);
	*m = (struct stand_memory){ 0 };
	return 0;
}

static uint32_t
stand_sync(struct stand *k, const struct pvr_user_sync *s)
{
	const struct stand_memory *m = stand_memory(k, s->handle);

	if (m == NULL || m->cpu != NULL || s->size == 0 || s->offset > m->is.size || s->size > m->is.size - s->offset) {
		k->wrong++;
		return STAND_WHY;
	}
	k->synced[k->syncs++ % 8] = *s;
	return 0;
}

static uint32_t
stand_call(void *ctx, enum pvr_user_call call, void *arg, size_t bytes)
{
	static const size_t size[PVR_USER_CALLS] = { [PVR_USER_INFO] = sizeof(struct pvr_user_info), [PVR_USER_MEMORY] = sizeof(struct pvr_user_memory),
		[PVR_USER_FREE] = sizeof(struct pvr_user_handle), [PVR_USER_SYNC] = sizeof(struct pvr_user_sync),
		[PVR_USER_SUBMIT] = sizeof(struct pvr_user_job), [PVR_USER_WAIT] = sizeof(struct pvr_user_wait),
		[PVR_USER_WRITTEN] = sizeof(struct pvr_user_written), [PVR_USER_DRAWN] = sizeof(struct pvr_user_drawn) };
	struct stand *k = ctx;

	k->wrong += bytes != size[call];
	if (call == k->refuses) {
		return STAND_WHY;
	}
	switch (call) {
	case PVR_USER_INFO:
		*(struct pvr_user_info *)arg = k->info;
		return 0;
	case PVR_USER_MEMORY:
		return stand_new(k, arg);
	case PVR_USER_FREE:
		return stand_free(k, ((struct pvr_user_handle *)arg)->handle);
	case PVR_USER_SYNC:
		return stand_sync(k, arg);
	case PVR_USER_SUBMIT:
		((struct pvr_user_job *)arg)->number = PVR_USER_JOB(PVR_USER_COMPUTE, 7);
		k->job = *(struct pvr_user_job *)arg;
		return 0;
	case PVR_USER_WAIT:
		((struct pvr_user_wait *)arg)->state = PVR_USER_FAILED;
		k->wait = *(struct pvr_user_wait *)arg;
		return 0;
	case PVR_USER_WRITTEN:
		k->written[k->writes++ % 4] = *(struct pvr_user_written *)arg;
		return 0;
	case PVR_USER_DRAWN:
		((struct pvr_user_drawn *)arg)->state = ((struct pvr_user_drawn *)arg)->surface == k->busy ? PVR_USER_NOT_YET : PVR_USER_DONE;
		k->drawn[k->asks++ % 8] = *(struct pvr_user_drawn *)arg;
		return 0;
	default:
		return STAND_WHY;
	}
}

static void *
stand_map(void *ctx, uint32_t type)
{
	struct stand *k = ctx;
	struct stand_memory *m;

	if (type == PVR_USER_STATUS_TYPE) {
		k->status_mapped = !k->no_status;
		return k->no_status ? NULL : &k->status;
	}
	m = stand_memory(k, type);
	if (m == NULL || m->mapped || k->no_map) {
		return NULL;
	}
	m->mapped = m->cpu != NULL;
	return m->cpu;
}

static void
stand_unmap(void *ctx, uint32_t type, void *cpu)
{
	struct stand *k = ctx;
	struct stand_memory *m = stand_memory(k, type);

	if (type == PVR_USER_STATUS_TYPE) {
		k->wrong += !k->status_mapped || cpu != &k->status;
		k->status_mapped = false;
	} else if (m == NULL || !m->mapped || m->cpu != cpu) {
		k->wrong++;
	} else {
		m->mapped = false;
	}
}

static void
stand_close(void *ctx)
{
	((struct stand *)ctx)->closed++;
}

static unsigned
stand_live(const struct stand *k)
{
	unsigned n = 0;

	for (unsigned i = 0; i < STAND_HANDLES; i++) {
		n += k->memory[i].used;
	}
	return n;
}

static struct mm_gpu *
stand_open(struct stand *k)
{
	static const struct pvr_service_ops ops = { stand_call, stand_map, stand_unmap, stand_close };

	return pvr_kernel_open((struct pvr_service){ &ops, k });
}

static struct stand
stand_like_the_phones(void)
{
	return (struct stand){ .info = { .version = PVR_USER_VERSION, .page = STAND_PAGE, .core = { 71, 2, 2448, 1212 } } };
}

/* -- the tests -- */

/* refused, the reason says `word`, and nothing is left behind */
static void
test_refused(struct stand k, const char *word, long at)
{
	struct mm_gpu *gpu = stand_open(&k);

	test_check(gpu == NULL, "a kernel that is not ours", at);
	if (gpu != NULL) {
		mm_gpu_close(gpu);
		return;
	}
	test_check(strstr(mm_last_error(), word) != NULL, "... and why", at);
	test_check(k.closed == 1 && !k.status_mapped && k.wrong == 0, "... closed", at);
}

static void
test_strangers(void)
{
	struct stand k = stand_like_the_phones();

	k.info.version++;
	test_refused(k, "version 2", 0);
	for (unsigned i = 0; i < 4; i++) {
		k = stand_like_the_phones();
		k.info.core[i]++;
		test_refused(k, "not supported: the core", i);
	}
	k = stand_like_the_phones();
	k.info.page = 0x3000;
	test_refused(k, "pages of 12288 bytes", 0);
	k = stand_like_the_phones();
	k.no_status = true;
	test_refused(k, "which jobs are over", 0);
	k = stand_like_the_phones();
	k.refuses = PVR_USER_INFO;
	test_refused(k, "0xe00002bc", 0);
	test_check(mm_gpu_open(NULL) == NULL && mm_last_error() != NULL, "no phone here", 0);
	test_check(mm_gpu_open("starbite") == NULL && strstr(mm_last_error(), "starbite") == NULL, "the phone's GPU as the frontend calls it", 0);
	test_check(mm_gpu_open("vulkan") == NULL && strstr(mm_last_error(), "\"vulkan\"") != NULL, "another GPU by name", 0);
}

static void
test_heaps(struct stand *k, struct mm_gpu *gpu)
{
	struct mm_bo bo[PVR_USER_HEAPS], more = { 0 };

	/* neither had nor given back in the order of their addresses */
	for (unsigned i = 0; i < PVR_USER_HEAPS; i++) {
		const unsigned heap = (i * 5 + 3) % PVR_USER_HEAPS;
		const uint64_t bytes = 1 + heap * STAND_PAGE;
		const struct stand_memory *m;

		if (!pvr_gpu(gpu)->ops->heap_new(gpu->impl, heap, bytes, "mmd-buffer", &bo[heap])) {
			test_check(false, "memory of the kernel's", heap);
			return;
		}
		m = stand_memory(k, i + 1);
		test_check(bo[heap].size == (heap + 1) * STAND_PAGE && bo[heap].gpu == m->is.gpu && bo[heap].cpu == m->cpu && m->is.heap == heap,
		    "it is where it was asked for", heap);
		test_check(((m->is.flags & PVR_USER_READ_ONLY) != 0) == (heap != PVR_USER_GENERAL), "what the core only reads", heap);
		test_check(bo[heap].exec == (heap == PVR_USER_SHADERS), "code", heap);
	}
	for (unsigned i = 0; i < PVR_USER_HEAPS; i++) {
		gpu->ops->bo_free(gpu->impl, &bo[(i * 5 + 2) % PVR_USER_HEAPS]);
		test_check(stand_live(k) == PVR_USER_HEAPS - 1 - i, "given back", i);
	}
	test_check(!gpu->ops->bo_new(gpu->impl, 0, false, NULL, &more) && !gpu->ops->bo_new(gpu->impl, UINT64_MAX, false, NULL, &more), "sizes there are not", 0);
	k->no_map = true;
	test_check(!gpu->ops->bo_new(gpu->impl, 5, false, NULL, &more) && stand_live(k) == 0, "memory that cannot be mapped goes back", stand_live(k));
	k->no_map = false;
	k->refuses = PVR_USER_MEMORY;
	test_check(!gpu->ops->bo_new(gpu->impl, 5, false, "mmd-texture", &more) && strstr(mm_last_error(), "mmd-texture") != NULL, "no memory, and for what", 0);
	k->refuses = 0;
}

static bool
test_synced(const struct stand *k, unsigned at, uint32_t handle, uint64_t offset, uint64_t size)
{
	const struct pvr_user_sync *s = &k->synced[at];

	return at < k->syncs && s->handle == handle && s->offset == offset && s->size == size;
}

/* the caller's own memory between two of the kernel's, and which bytes of it are synced */
static void
test_imported(struct stand *k, struct mm_gpu *gpu)
{
	struct mm_bo front, own, behind, second;
	struct mm_gpu_stats stats;
	uint8_t *pages;

	if (posix_memalign((void **)&pages, STAND_PAGE, 3 * STAND_PAGE) != 0) {
		abort();
	}
	if (!gpu->ops->bo_new(gpu->impl, 1, false, NULL, &front) || !gpu->ops->bo_import(gpu->impl, pages + 100, STAND_PAGE, NULL, &own) ||
	    !gpu->ops->bo_new(gpu->impl, 1, false, NULL, &behind) || !gpu->ops->bo_import(gpu->impl, pages + 2 * STAND_PAGE, 64, NULL, &second)) {
		test_check(false, "the caller's memory", 0);
		free(pages);
		return;
	}
	test_check(stand_memory(k, 2)->is.pages == (uintptr_t)pages && stand_memory(k, 2)->is.size == 2 * STAND_PAGE, "whole pages of the caller's", 0);
	test_check(own.cpu == pages + 100 && own.gpu == stand_memory(k, 2)->is.gpu + 100 && own.size == STAND_PAGE && own.imported, "the part that was asked for", 0);
	gpu->ops->sync(gpu->impl, &(struct mm_range){ .gpu = front.gpu, .size = STAND_PAGE }, 1);
	test_check(k->syncs == 0, "the kernel's own memory is not cached", k->syncs);
	gpu->ops->sync(gpu->impl, &(struct mm_range){ .gpu = own.gpu + 28, .size = 200 }, 1);
	test_check(test_synced(k, 0, 2, 128, 200) && k->syncs == 1, "some of the caller's bytes", k->syncs);
	gpu->ops->sync(gpu->impl, &(struct mm_range){ .gpu = front.gpu, .size = own.gpu + 412 - front.gpu }, 1);
	test_check(test_synced(k, 1, 2, 0, 512) && k->syncs == 2, "over memory of both kinds", k->syncs);
	gpu->ops->sync(gpu->impl, NULL, 0);
	test_check(test_synced(k, 2, 2, 0, 2 * STAND_PAGE) && test_synced(k, 3, 4, 0, STAND_PAGE) && k->syncs == 4, "all of the caller's", k->syncs);
	mm_gpu_get_stats(gpu, &stats);
	test_check(stats.host_syncs == 4 && stats.host_sync_bytes == 712 + 3 * STAND_PAGE, "counted", (long)stats.host_sync_bytes);
	test_check(!gpu->ops->bo_import(gpu->impl, pages, 0, NULL, &(struct mm_bo){ 0 }) && !gpu->ops->bo_import(gpu->impl, pages + 1, UINT64_MAX, NULL, &(struct mm_bo){ 0 }),
	    "sizes there are not", 1);
	gpu->ops->bo_free(gpu->impl, &own);
	test_check(stand_memory(k, 2) == NULL && stand_live(k) == 3, "given back by an address inside it", stand_live(k));
	k->syncs = 0;
	gpu->ops->sync(gpu->impl, NULL, 0);
	test_check(k->syncs == 1, "what has gone is not synced", k->syncs);
	free(pages);
}

static void
test_jobs_handed_over(struct stand *k, struct mm_gpu *gpu)
{
	const struct pvr_gpu_ops *ops = pvr_gpu(gpu)->ops;
	struct pvr_user_job job = { .queue = PVR_USER_COMPUTE, .size = sizeof(job), .grid = { .list = 0x1234 } };
	uint32_t state = PVR_USER_DONE;

	test_check(ops->kick(gpu->impl, &job) && k->job.grid.list == 0x1234 && job.number == PVR_USER_JOB(PVR_USER_COMPUTE, 7), "a job and its number", 0);
	test_check(ops->wait(gpu->impl, job.number, 99, &state) && k->wait.job == job.number && k->wait.ns == 99 && state == PVR_USER_FAILED, "a wait", state);
	k->status = (struct pvr_user_status){ .over = { 3, 9 }, .failed = 2 };
	test_check(ops->over(gpu->impl, PVR_USER_PICTURES) == 3 && ops->over(gpu->impl, PVR_USER_COMPUTE) == 9 && ops->failures(gpu->impl) == 2, "what is over", 0);
	k->refuses = PVR_USER_SUBMIT;
	test_check(!ops->kick(gpu->impl, &job) && strstr(mm_last_error(), "a compute job: 0xe00002bc") != NULL, "a job it does not take", 0);
	k->refuses = PVR_USER_WAIT;
	test_check(!ops->wait(gpu->impl, job.number, 0, &state), "a wait it does not take", 0);
	k->refuses = 0;
}

/* what a job says of three surfaces, the last one twice in its memory: it reads the first, writes the second and third */
static void
test_surfaces(struct stand *k, struct mm_gpu *gpu)
{
	static const uint32_t id[4] = { 30, 9, 21, 21 };
	struct pvr_work work = { .job = { .queue = PVR_USER_COMPUTE, .size = sizeof(work.job) } };
	struct mm_range range[5];
	struct mm_bo bo[4], own;
	uint64_t number;
	void *pages;

	if (posix_memalign(&pages, STAND_PAGE, 4 * STAND_PAGE) != 0) {
		abort();
	}
	if (!gpu->ops->bo_new(gpu->impl, 1, false, NULL, &own)) {
		test_check(false, "memory of the kernel's", 9);
		free(pages);
		return;
	}
	for (unsigned i = 0; i < 4; i++) {
		test_check(gpu->ops->bo_import(gpu->impl, (uint8_t *)pages + i * STAND_PAGE, STAND_PAGE, NULL, &bo[i]), "a surface's pages", i);
		gpu->ops->bo_surface(gpu->impl, &bo[i], id[i]);
		range[i] = (struct mm_range){ .gpu = bo[i].gpu + 256, .size = 64, .written = i != 0 };
	}
	range[4] = (struct mm_range){ .gpu = own.gpu, .size = STAND_PAGE, .written = true };
	work.uses = work.early = (struct pvr_ranges){ range, 5, false };
	/* nobody else draws */
	test_check(gpu->ops->submit(gpu->impl, (uintptr_t)&work, 0, &number) && k->asks == 0, "no question", k->asks);
	test_check(k->writes == 2 && k->written[0].surface == 9 && k->written[1].surface == 21, "the surfaces it writes, each once", k->writes);
	test_check(k->written[0].job == work.job.number && k->written[1].job == work.job.number, "... with this job", (long)k->written[0].job);
	k->status.drawing = 1;
	k->busy = 9;
	(void)gpu->ops->submit(gpu->impl, (uintptr_t)&work, 0, &number);
	test_check(k->asks == 3 && k->drawn[0].surface == 9 && k->drawn[1].surface == 21 && k->drawn[2].surface == 30, "asked for all it reaches", k->asks);
	test_check(k->drawn[0].ns != 0 && k->drawn[1].ns != 0 && k->drawn[2].ns != 0, "... and waited", 0);
	(void)gpu->ops->submit(gpu->impl, (uintptr_t)&work, 0, &number);
	test_check(k->asks == 6 && k->drawn[3].ns == 0 && k->drawn[4].ns != 0, "no second wait for the one that is late", (long)k->drawn[3].ns);
	k->busy = 0;
	(void)gpu->ops->submit(gpu->impl, (uintptr_t)&work, 0, &number);
	(void)gpu->ops->submit(gpu->impl, (uintptr_t)&work, 0, &number);
	test_check(k->asks == 12 && k->drawn[9 % 8].ns != 0, "waited for again once it was through", k->asks);
	/* one that uses anything */
	k->writes = k->asks = 0;
	work.uses = work.early = (struct pvr_ranges){ NULL, 0, true };
	(void)gpu->ops->submit(gpu->impl, (uintptr_t)&work, 0, &number);
	test_check(k->writes == 3 && k->asks == 3, "all surfaces", k->writes);
	/* one the kernel does not take writes nothing */
	k->refuses = PVR_USER_SUBMIT;
	test_check(!gpu->ops->submit(gpu->impl, (uintptr_t)&work, 0, &number) && k->writes == 3, "a refused job", k->writes);
	k->refuses = 0;
	gpu->ops->bo_free(gpu->impl, &bo[1]);
	(void)gpu->ops->submit(gpu->impl, (uintptr_t)&work, 0, &number);
	test_check(k->writes == 5 && k->asks == 8, "one surface less", k->writes);
	k->writes = 3;
	k->asks = 6;
	for (unsigned i = 0; i < 4; i++) {
		if (i != 1) {
			gpu->ops->bo_free(gpu->impl, &bo[i]);
		}
	}
	(void)gpu->ops->submit(gpu->impl, (uintptr_t)&work, 0, &number);
	test_check(k->writes == 3 && k->asks == 6, "surfaces that have gone", k->writes);
	gpu->ops->bo_free(gpu->impl, &own);
	k->status.drawing = 0;
	free(pages);
}

/* the whole driver over it: a sampler's state is in memory of the kernel's, and all of it goes with the device */
static void
test_device_over(struct stand *k, struct mm_gpu *gpu)
{
	const unsigned had = stand_live(k);
	struct mm_device *device = mm_device_new(gpu);
	struct mm_sampler *sampler = mm_sampler_new(device, 1, 1, 0, 0);

	test_check(sampler != NULL && stand_live(k) > had, "a device over the kernel", stand_live(k));
	mm_sampler_destroy(sampler);
	mm_device_destroy(device);
	test_check(stand_live(k) == had, "and what it had", stand_live(k));
}

void
test_kernel_service(void)
{
	struct stand k = stand_like_the_phones();
	struct mm_gpu *gpu;

	test_strangers();
	gpu = stand_open(&k);
	if (gpu == NULL) {
		test_check(false, "the kernel's service", 0);
		return;
	}
	test_check(gpu->sync_by_caller && !gpu->simulated && k.status_mapped, "the phone's GPU", 0);
	test_heaps(&k, gpu);
	test_imported(&k, gpu);
	test_jobs_handed_over(&k, gpu);
	test_surfaces(&k, gpu);
	test_device_over(&k, gpu);
	/* three pieces are left from above */
	mm_gpu_close(gpu);
	test_check(stand_live(&k) == 0 && !k.status_mapped && k.closed == 1, "all given back", stand_live(&k));
	test_check(k.wrong == 0, "calls the kernel would not take", k.wrong);
}
