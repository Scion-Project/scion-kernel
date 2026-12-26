/* SPDX-License-Identifier: MIT-0 */
#include "pvr_fake.h"

#include "hakios.pvr_heap.h"
#include "mm_log.h"
#include "pvr_stats.h"
#include "pvr_submit.h"

#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

#define PVR_FAKE_PAGE   0x4000ull       /* what Apple's kernels map */

struct pvr_fake_memory {
	struct pvr_fake_memory *next;
	uint8_t *cpu;
	uint64_t gpu, size;
	unsigned kind;                  /* MM_BO_KIND_ */
	bool imported;
};

static const struct { uint64_t base, size; } pvr_fake_heap[PVR_USER_HEAPS] = {
	[PVR_USER_GENERAL] = { PVR_HEAP_GENERAL_BASE, PVR_HEAP_GENERAL_SIZE },
	[PVR_USER_PROGRAMS] = { PVR_HEAP_PDS_BASE, PVR_HEAP_PDS_SIZE },
	[PVR_USER_SHADERS] = { PVR_HEAP_USC_BASE, PVR_HEAP_USC_SIZE },
	[PVR_USER_LISTS] = { PVR_HEAP_LISTS_BASE, PVR_HEAP_LISTS_SIZE },
	[PVR_USER_RECORDS] = { PVR_HEAP_RECORDS_BASE, PVR_HEAP_RECORDS_SIZE },
	[PVR_USER_STATES] = { PVR_HEAP_STATES_BASE, PVR_HEAP_STATES_SIZE },
};

/* -- memory -- */

/* The first gap that is large enough, with a page behind each piece that is nobody's. The lock is held */
static struct pvr_fake_memory **
pvr_fake_gap(struct pvr_fake *fake, enum pvr_user_heap heap, uint64_t size, uint64_t *gpu)
{
	struct pvr_fake_memory **link = &fake->memory[heap];

	*gpu = pvr_fake_heap[heap].base + PVR_FAKE_PAGE;
	while (*link != NULL && (*link)->gpu - *gpu < size + PVR_FAKE_PAGE) {
		*gpu = (*link)->gpu + (*link)->size + PVR_FAKE_PAGE;
		link = &(*link)->next;
	}
	return *gpu + size <= pvr_fake_heap[heap].base + pvr_fake_heap[heap].size ? link : NULL;
}

static bool
pvr_fake_add(struct pvr_fake *fake, enum pvr_user_heap heap, uint8_t *cpu, uint64_t size, bool imported, const char *name, struct mm_bo *out)
{
	struct pvr_fake_memory *m = calloc(1, sizeof(*m)), **link;

	if (m == NULL) {
		return false;
	}
	pthread_mutex_lock(&fake->lock);
	if ((link = pvr_fake_gap(fake, heap, size, &m->gpu)) != NULL) {
		m->next = *link;
		*link = m;
		m->cpu = cpu;
		m->size = size;
		m->imported = imported;
		m->kind = pvr_stats_new(&fake->stats, name, imported, size);
		*out = (struct mm_bo){ .cpu = cpu, .gpu = m->gpu, .size = size, .exec = heap == PVR_USER_SHADERS, .imported = imported, .name = name };
	}
	pthread_mutex_unlock(&fake->lock);
	if (link == NULL) {
		free(m);
	}
	return link != NULL;
}

static bool
pvr_fake_too_much(struct pvr_fake *fake, uint64_t size)
{
	uint64_t bytes = size;

	pthread_mutex_lock(&fake->lock);
	for (unsigned kind = 0; kind < MM_BO_KINDS; kind++) {
		bytes += fake->stats.live_bytes[kind];
	}
	pthread_mutex_unlock(&fake->lock);
	return size == 0 || (fake->memory_most != 0 && bytes > fake->memory_most);
}

static bool
pvr_fake_heap_new(void *impl, enum pvr_user_heap heap, uint64_t bytes, const char *name, struct mm_bo *out)
{
	const uint64_t size = (bytes + PVR_FAKE_PAGE - 1) & ~(PVR_FAKE_PAGE - 1);
	void *cpu;

	/* what writes behind the end of it is caught */
	if (pvr_fake_too_much(impl, size) || (cpu = mmap(NULL, size + PVR_FAKE_PAGE, PROT_NONE, MAP_PRIVATE | MAP_ANON, -1, 0)) == MAP_FAILED) {
		return false;
	}
	if (mprotect(cpu, size, PROT_READ | PROT_WRITE) != 0 || !pvr_fake_add(impl, heap, cpu, size, false, name, out)) {
		munmap(cpu, size + PVR_FAKE_PAGE);
		return false;
	}
	return true;
}

static bool
pvr_fake_new_memory(void *impl, uint64_t size, bool exec, const char *name, struct mm_bo *out)
{
	return pvr_fake_heap_new(impl, exec ? PVR_USER_SHADERS : PVR_USER_GENERAL, size, name, out);
}

static bool
pvr_fake_import(void *impl, void *cpu, uint64_t size, const char *name, struct mm_bo *out)
{
	return size != 0 && pvr_fake_add(impl, PVR_USER_GENERAL, cpu, size, true, name, out);
}

static void
pvr_fake_free(void *impl, struct mm_bo *bo)
{
	struct pvr_fake *fake = impl;
	struct pvr_fake_memory *gone = NULL;

	pthread_mutex_lock(&fake->lock);
	for (unsigned heap = 0; gone == NULL && heap < PVR_USER_HEAPS; heap++) {
		for (struct pvr_fake_memory **link = &fake->memory[heap]; *link != NULL; link = &(*link)->next) {
			if ((*link)->gpu == bo->gpu) {
				gone = *link;
				*link = gone->next;
				break;
			}
		}
	}
	if (gone == NULL) {
		abort();                /* given back twice */
	}
	pvr_stats_gone(&fake->stats, gone->kind, gone->size);
	pthread_mutex_unlock(&fake->lock);
	if (!gone->imported) {
		munmap(gone->cpu, gone->size + PVR_FAKE_PAGE);
	}
	free(gone);
	*bo = (struct mm_bo){ 0 };
}

static void
pvr_fake_surface(void *impl, const struct mm_bo *bo, uint32_t surface)
{
	((struct pvr_fake *)impl)->surface = bo->imported ? surface : 0;
}

void *
pvr_fake_at(struct pvr_fake *fake, uint64_t gpu, uint64_t bytes)
{
	void *cpu = NULL;

	pthread_mutex_lock(&fake->lock);
	for (unsigned heap = 0; heap < PVR_USER_HEAPS; heap++) {
		for (const struct pvr_fake_memory *m = fake->memory[heap]; m != NULL; m = m->next) {
			if (gpu >= m->gpu && gpu - m->gpu <= m->size && bytes <= m->size - (gpu - m->gpu)) {
				cpu = m->cpu + (gpu - m->gpu);
			}
		}
	}
	pthread_mutex_unlock(&fake->lock);
	return cpu;
}

uint64_t
pvr_fake_room(struct pvr_fake *fake, uint64_t gpu)
{
	uint64_t room = 0;

	pthread_mutex_lock(&fake->lock);
	for (unsigned heap = 0; heap < PVR_USER_HEAPS; heap++) {
		for (const struct pvr_fake_memory *m = fake->memory[heap]; m != NULL; m = m->next) {
			room = gpu >= m->gpu && gpu - m->gpu < m->size ? m->size - (gpu - m->gpu) : room;
		}
	}
	pthread_mutex_unlock(&fake->lock);
	return room;
}

unsigned
pvr_fake_live(struct pvr_fake *fake, enum pvr_user_heap heap)
{
	unsigned n = 0;

	pthread_mutex_lock(&fake->lock);
	for (const struct pvr_fake_memory *m = fake->memory[heap]; m != NULL; m = m->next) {
		n++;
	}
	pthread_mutex_unlock(&fake->lock);
	return n;
}

/* -- jobs -- */

static bool
pvr_fake_kick(void *impl, struct pvr_user_job *job)
{
	struct pvr_fake *fake = impl;

	if (job->queue >= PVR_USER_QUEUES || job->size != sizeof(*job)) {
		mm_set_error(MM_DRIVER ": the tests' GPU: a job of queue %u and %u bytes", job->queue, job->size);
		return false;
	}
	pthread_mutex_lock(&fake->lock);
	job->number = PVR_USER_JOB(job->queue, ++fake->last[job->queue]);
	if (!fake->slow) {
		fake->over[job->queue] = fake->last[job->queue];
	}
	fake->failures += job->number == fake->failed;
	fake->job[fake->jobs++ % PVR_FAKE_JOBS] = *job;
	fake->stats.submits++;
	pthread_mutex_unlock(&fake->lock);
	if (fake->run != NULL) {
		fake->run(fake, job, fake->context);
	}
	return true;
}

static bool
pvr_fake_wait(void *impl, uint64_t number, uint64_t ns, uint32_t *state)
{
	const uint32_t queue = PVR_USER_JOB_QUEUE(number);
	const uint64_t place = PVR_USER_JOB_PLACE(number);
	struct pvr_fake *fake = impl;
	bool there;

	pthread_mutex_lock(&fake->lock);
	fake->stats.waits++;
	if ((there = queue < PVR_USER_QUEUES && place <= fake->last[queue])) {
		if (ns != 0 && place > fake->over[queue]) {
			fake->over[queue] = place;
		}
		*state = place > fake->over[queue] ? PVR_USER_NOT_YET : number == fake->failed ? PVR_USER_FAILED : PVR_USER_DONE;
	}
	pthread_mutex_unlock(&fake->lock);
	return there;
}

static uint64_t
pvr_fake_failures(void *impl)
{
	struct pvr_fake *fake = impl;
	uint64_t failures;

	pthread_mutex_lock(&fake->lock);
	failures = fake->failures;
	pthread_mutex_unlock(&fake->lock);
	return failures;
}

static uint64_t
pvr_fake_over(void *impl, enum pvr_user_queue queue)
{
	struct pvr_fake *fake = impl;
	uint64_t over;

	pthread_mutex_lock(&fake->lock);
	over = fake->over[queue];
	pthread_mutex_unlock(&fake->lock);
	return over;
}

/* -- itself -- */

static void
pvr_fake_stats(void *impl, struct mm_gpu_stats *out)
{
	struct pvr_fake *fake = impl;

	pthread_mutex_lock(&fake->lock);
	*out = fake->stats;
	pthread_mutex_unlock(&fake->lock);
}

static void
pvr_fake_close(void *impl)
{
	struct pvr_fake *fake = impl;

	for (unsigned heap = 0; heap < PVR_USER_HEAPS; heap++) {
		while (fake->memory[heap] != NULL) {
			pvr_fake_free(fake, &(struct mm_bo){ .gpu = fake->memory[heap]->gpu });
		}
	}
	pvr_hazards_end(&fake->gpu.hazards);
	pthread_mutex_destroy(&fake->lock);
	free(fake);
}

struct pvr_fake *
pvr_fake_new(void)
{
	static const struct mm_gpu_ops common = { .bo_new = pvr_fake_new_memory, .bo_import = pvr_fake_import, .bo_free = pvr_fake_free,
		.submit = pvr_submit, .wait = pvr_submit_wait, .bo_surface = pvr_fake_surface };
	static const struct pvr_gpu_ops own = { .heap_new = pvr_fake_heap_new, .kick = pvr_fake_kick, .wait = pvr_fake_wait, .over = pvr_fake_over,
		.failures = pvr_fake_failures, .stats = pvr_fake_stats, .close = pvr_fake_close };
	struct pvr_fake *fake = calloc(1, sizeof(*fake));

	if (fake != NULL) {
		pthread_mutex_init(&fake->lock, NULL);
		fake->gpu.gpu = (struct mm_gpu){ .ops = &common, .impl = fake, .simulated = true };
		fake->gpu.ops = &own;
		pvr_hazards_begin(&fake->gpu.hazards);
	}
	return fake;
}
