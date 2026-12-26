/* SPDX-License-Identifier: MIT-0 */
#include "pvr_kept.h"
#include "pvr_key.h"

#include "mm_driver.h"

#include <stdlib.h>

#define PVR_KEPT_WORDS_MOST     0x1000000u      /* 64 MiB: no entry is that large, and sizes below it cannot overflow */

void
mm_device_set_cache(struct mm_device *dev, const char *dir)
{
	dev->cache.driver = MM_DRIVER;
	dev->cache.version = PVR_CACHE_VERSION;
	dev->cache.info_size = sizeof(struct pvr_program);
	dev->cache.layout_size = sizeof(struct pvr_facts);
	mm_shader_cache_open(&dev->cache, dir);
}

static void *
pvr_kept_part(const uint8_t **at, size_t bytes)
{
	void *part = malloc(bytes != 0 ? bytes : 1);

	if (part != NULL) {
		memcpy(part, *at, bytes);
	}
	*at += bytes;
	return part;
}

/* the arrays are one behind the other, as the structure counts them */
static bool
pvr_kept_take(struct pvr_program *p, const struct util_dynarray *arrays)
{
	const uint8_t *at = arrays->data;
	size_t words = (size_t)p->count * 4, shared = (size_t)p->n_shared * sizeof(p->shared[0]);

	p->words = NULL;
	p->shared = NULL;
	p->tables = NULL;
	p->wrong = NULL;
	if (p->count == 0 || p->count > PVR_KEPT_WORDS_MOST || p->n_shared > PVR_SHAREDS_MOST || words + shared + p->table_bytes != arrays->size) {
		return false;
	}
	p->words = pvr_kept_part(&at, words);
	p->shared = pvr_kept_part(&at, shared);
	p->tables = p->table_bytes != 0 ? pvr_kept_part(&at, p->table_bytes) : NULL;
	if (p->words == NULL || p->shared == NULL || (p->table_bytes != 0 && p->tables == NULL)) {
		pvr_program_end(p);
		return false;
	}
	return true;
}

bool
pvr_kept_load(struct mm_device *dev, const blake3_hash key, struct pvr_compiled *out)
{
	struct util_dynarray arrays;
	bool there;

	util_dynarray_init(&arrays, NULL);
	there = mm_shader_cache_load(&dev->cache, key, &out->program, &out->facts, &arrays) && pvr_kept_take(&out->program, &arrays);
	util_dynarray_fini(&arrays);
	if (!there) {
		memset(out, 0, sizeof(*out));
	}
	return there;
}

/* a shader without tables, or without registers of its own, has nowhere for them either */
static void
pvr_kept_add(struct util_dynarray *arrays, const void *part, size_t bytes)
{
	if (bytes != 0) {
		util_dynarray_append_array(arrays, uint8_t, part, bytes);
	}
}

void
pvr_kept_store(struct mm_device *dev, const blake3_hash key, const struct pvr_compiled *made)
{
	struct pvr_program p = made->program;
	struct util_dynarray arrays;

	util_dynarray_init(&arrays, NULL);
	pvr_kept_add(&arrays, p.words, p.count * 4);
	pvr_kept_add(&arrays, p.shared, p.n_shared * sizeof(p.shared[0]));
	pvr_kept_add(&arrays, p.tables, p.table_bytes);
	p.words = NULL;
	p.shared = NULL;
	p.tables = NULL;
	mm_shader_cache_store(&dev->cache, key, &p, &made->facts, &arrays);
	util_dynarray_fini(&arrays);
}
