/* SPDX-License-Identifier: MIT-0 */
/*
 * What is around a program's connection (hakios.pvr_client.h), for the tests: the kernel's memory, pieces of the
 * program's own that nobody else may have while they are in use, a picture, a grid, and a core that only looks at what
 * the kernel put into a grid's job. The test defines CHECK() before.
 */
#ifndef PVR_PROGRAM_MODEL_H
#define PVR_PROGRAM_MODEL_H

#include "pvr_draw_model.h"
#include "hakios.pvr_client.h"

/* -- the kernel's memory, every piece somewhere else -- */
static uint32_t pages_out, page_next;
static bool no_pages;

static bool
take(void *ctx, struct pvr_pages *p, uint32_t pages)
{
	(void)ctx;
	CHECK(p->pages == 0 && pages != 0 && pages % 4 == 0);
	if (no_pages) return false;
	*p = (struct pvr_pages){ (void *)(uintptr_t)(page_next + 4), pages };
	page_next += pages + 4;
	pages_out += pages;
	return true;
}

static uint64_t
address(void *ctx, const struct pvr_pages *p, uint32_t page)
{
	(void)ctx;
	CHECK(page < p->pages);
	return 0x880000000ull + ((uint64_t)(uintptr_t)p->owner + page) * 4096;
}

static void
give(void *ctx, struct pvr_pages *p)
{
	(void)ctx;
	pages_out -= p->pages;
	*p = (struct pvr_pages){ NULL, 0 };
}

static bool is_page(uint64_t pa) { return pa >= 0x880000000ull && pa < 0x880000000ull + ((uint64_t)page_next + 4) * 4096; }
static const struct pvr_pages_io pages = { take, address, give, NULL };

/* -- programs' memory -- */
struct piece { uint64_t pa, size, run; bool out; uint32_t back; };
static struct piece piece[16];
static uint32_t pieces_back;

static uint64_t
where(void *ctx, void *owner, uint64_t off, uint64_t *len)
{
	const struct piece *p = owner;
	(void)ctx;
	CHECK(off < p->size && p->out);
	*len = p->run - off % p->run;
	return p->pa + off / p->run * (p->run + 0x100000) + off % p->run;
}

static void
back(void *ctx, void *owner)
{
	struct piece *p = owner;
	(void)ctx;
	CHECK(p->out);
	p->out = false;
	p->back++;
	pieces_back++;
}
static const struct pvr_client_io client_io = { where, back, NULL };

static struct piece *
a_piece(uint32_t i, uint64_t size, uint64_t run)
{
	piece[i] = (struct piece){ 0x900000000ull + ((uint64_t)i << 28), size, run, true, 0 };
	return &piece[i];
}

static struct pvr_user_job
a_picture(uint32_t width, uint32_t height)
{
	struct pvr_user_job j;
	memset(&j, 0, sizeof(j));
	j.queue = PVR_USER_PICTURES;
	j.size = sizeof(j);
	j.pass.width = width; j.pass.height = height; j.pass.pixel_words = 1;
	j.pass.root = PVR_HEAP_GENERAL_BASE + 0x4000;
	j.pass.end.images = 1; j.pass.spill.images = 2;
	{
		const struct pvr_store s = { .va = PVR_HEAP_GENERAL_BASE + 0x10000, .pack = PVR_PACK_8_8_8_8, .normalised = true, .halves = true, .swizzle = { 2, 1, 0, 3 }, .srgb = 1, .stride = (width + 15) & ~15u };
		const struct pvr_store t = { .va = PVR_HEAP_GENERAL_BASE + 0x20000, .pack = PVR_PACK_32, .swizzle = { 0, 5, 5, 5 }, .width = 8192, .height = 8192 };
		pvr_target_image(j.pass.end.image[0], &s, width, height);
		pvr_target_image(j.pass.spill.image[0], &s, width, height);
		pvr_target_image(j.pass.spill.image[1], &t, width, height);
	}
	return j;
}

static struct pvr_user_job
a_grid(void)
{
	struct pvr_user_job j;
	memset(&j, 0, sizeof(j));
	j.queue = PVR_USER_COMPUTE;
	j.size = sizeof(j);
	j.grid.list = PVR_HEAP_GENERAL_BASE + 0x20;
	return j;
}

/* -- a compute "core": it only looks at what the kernel put in -- */
static uint32_t grids, grid_flags;
static bool
core_grid(uint32_t cx, uint32_t body, uint32_t size)
{
	const uint64_t stack = m64(body + 0x20), borders = m64(body + 8) << 2, state = m64(body + 0x30);
	uint64_t entry = 0;
	CHECK(size == 128 && m(cx + 0x48) == 5000 && (stack & 0xff) == 0 && m64(body + 0x18) != 0 && m64(body + 0x10) == m64(body + 8));
	CHECK(draw_walk(cx, stack, false, NULL) != 0 && draw_walk(cx, stack + 0x7ff, false, NULL) != 0 && draw_walk(cx, state + 0x3ff, false, NULL) != 0);
	CHECK(state >= stack + 0x800 || state + 0x400 <= stack);
	CHECK(draw_walk(cx, borders, false, &entry) != 0 && (entry >> 1 & 1) != 0);     /* read only */
	grids++;
	grid_flags = m(body + 0x40);
	return true;
}

#endif
