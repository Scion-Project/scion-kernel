/* SPDX-License-Identifier: MIT-0 */
/*
 * The page tables of a PowerVR core with the fourth version of its MMU (the DXT in the Tensor G5): how the GPU finds
 * a buffer. Plain C with no kernel headers (tools/pvr_mmu_test.c runs it against a walker written separately).
 *
 *   a GPU address (40 bits)   39..30 the catalogue's entry | 29..21 the directory's | the rest: the table's, the page
 *   catalogue   1024 entries of 32 bits: a directory's address >> 12 in bits 31..4, bit 0 valid
 *   directory   512 of 64 bits: a table's address in bits 39..5, bit 0 valid. Each covers 2 MiB, whatever the page size
 *   table       64 bits an entry, 512 of them with 4 KiB pages and 128 with 16 KiB: the page's address, how the GPU's
 *               cache treats it in bits 61..58, bit 1 read only, bit 0 valid
 *
 * The page size is not in the entries. Four registers each give a range of GPU addresses its size, the first that
 * matches wins, and what is in none has 4 KiB pages. This kernel only reads them: whoever starts the firmware wrote
 * them. A table built for the wrong size sends the GPU to other memory than was meant, so the size is asked for,
 * never assumed (pvr_mmu_shift()).
 *
 * The order of writes is part of the format, because the GPU may walk at any time: a page's entry before the
 * directory's that leads to it, that before the catalogue's, a barrier between; and a 64-bit entry, written here as
 * two halves, gets its valid bit last and loses it first. After any change the firmware has to be told to forget what
 * the GPU remembers (hakios.pvr_vm.h): until it has, a cleared entry can still be in use.
 *
 * The core's own lists (hakios.pvr_freelist.h) hold addresses of memory, not of the GPU's: a shader that wrote one could
 * reach anything. Two things keep shaders away. Their pages have a bit that lets only the core's sorting unit write.
 * And where the lists proper are is only in a second catalogue, which the firmware gives to that unit alone and which has
 * nothing else but what both need. A firmware that does not do that has everything in the first (`guarded` is 0).
 *
 * Tables are kept until the whole address space goes: an empty one costs 4 KiB, a freed one the GPU still
 * remembers costs somebody else's memory. All address spaces take theirs from one pool, so each gets at most as many as
 * are left for the others: a program that wants them all ends with half, and the next one still has room.
 *
 * Sources: the entries' bits and the ranges' from the vendor's register headers (dual MIT/GPL), and the order from the
 * Pixel 10 Pro port's MMU.md (Anders Madsen, MIT; see NOTICE). No code of either is here. Not run on a phone.
 */
#ifndef _HAKIOS_PVR_MMU_H_
#define _HAKIOS_PVR_MMU_H_

#include <stdbool.h>
#include <stdint.h>
#include "hakios.pvr_pool.h"

#define PVR_MMU_VA_BITS         40u
#define PVR_MMU_PA_LIMIT        (1ull << 40)
#define PVR_MMU_PC_SHIFT        30u
#define PVR_MMU_PD_SHIFT        21u
#define PVR_MMU_PD_ENTRIES      512u
#define PVR_MMU_VALID           1ull
#define PVR_MMU_READ_ONLY       2ull
#define PVR_MMU_WRITE_BACK      0x3c00000000000000ull   /* the GPU's cache: write-back, allocated on reads and writes */
#define PVR_MMU_CORE_ONLY       0x4000000000000000ull   /* only the sorting unit writes there */
#define PVR_MMU_PAGE_ADDRESS    0xfffffff000ull
#define PVR_MMU_TABLE_ADDRESS   0xffffffffe0ull

/* what the sorting unit keeps of a picture, in both catalogues, and its lists of pages, in the second alone: 1 GiB each, so
 * that each is one entry of a catalogue */
#define PVR_MMU_KEEPS_BASE      0xfa00000000ull
#define PVR_MMU_PAGES_BASE      0xfa40000000ull
#define PVR_MMU_PM_SIZE         0x40000000ull

/* the four page size registers, 8 bytes apart, and the two that say what the MMU last refused */
#define PVR_CR_MMU_RANGE        0xe350u
#define PVR_MMU_RANGES          4u
#define PVR_CR_MMU_FAULT        0xe150u
#define PVR_CR_MMU_FAULT_FW     0xe160u

enum {
	PVR_MMU_OK = 0,
	PVR_MMU_BAD = -1,       /* not aligned, out of range, or a page size this does not build */
	PVR_MMU_TAKEN = -2,     /* something is mapped there already */
	PVR_MMU_FULL = -3,      /* no page for a table, or this address space has its share of them */
	PVR_MMU_BROKEN = -4,    /* a table holds an entry that this did not write */
};

/* who may do what with a page */
enum pvr_mmu_use {
	PVR_MMU_ANY = 0,
	PVR_MMU_READS = 1,              /* read only */
	PVR_MMU_CORE = 2,               /* the sorting unit's: read by all who find it, written by none else */
};

struct pvr_mmu {
	struct pvr_pool *pool;
	void (*flush)(void *ctx);       /* everything written so far is out; called with the pool's io's ctx */
	uint64_t reserved_pa;           /* the reserved range's start, as the GPU's memory accesses name it */
	uint32_t root;                  /* the catalogue: an offset in it */
	uint32_t guarded;               /* the second one, or 0 */
	uint32_t tables;                /* below them */
};

/* a page's size as a shift, at `va`: 12, 14, .. 21, or 0: a size there is no such thing as */
static inline uint32_t
pvr_mmu_shift_at(const uint64_t ranges[PVR_MMU_RANGES], uint64_t va)
{
	for (uint32_t i = 0; i < PVR_MMU_RANGES; i++) {
		const uint64_t first = ranges[i] & 0x7ffffu, last = (ranges[i] >> 19) & 0x7ffffu;
		const uint32_t size = (uint32_t)(ranges[i] >> 38) & 7u;
		if (ranges[i] == 0 || (va >> PVR_MMU_PD_SHIFT) < first || (va >> PVR_MMU_PD_SHIFT) > last) {
			continue;
		}
		return size < 5 ? 12u + 2u * size : size == 5 ? 21u : 0;
	}
	return 12;
}

/* ... the same over all of [base, base + size), which are multiples of 2 MiB; 0: it is not the same, or nothing */
static inline uint32_t
pvr_mmu_shift(const uint64_t ranges[PVR_MMU_RANGES], uint64_t base, uint64_t size)
{
	const uint64_t step = 1ull << PVR_MMU_PD_SHIFT;
	const uint32_t shift = pvr_mmu_shift_at(ranges, base);

	if (size == 0 || ((base | size) & (step - 1)) != 0) {
		return 0;
	}
	for (uint32_t i = 0; i < PVR_MMU_RANGES; i++) {         /* it can only change where a range starts or has ended */
		const uint64_t start = (ranges[i] & 0x7ffffu) * step, after = (((ranges[i] >> 19) & 0x7ffffu) + 1) * step;
		if (ranges[i] == 0) {
			continue;
		}
		if ((start > base && start - base < size && pvr_mmu_shift_at(ranges, start) != shift) ||
		    (after > base && after - base < size && pvr_mmu_shift_at(ranges, after) != shift)) {
			return 0;
		}
	}
	return shift;
}

static inline int
pvr_mmu_init(struct pvr_mmu *m, struct pvr_pool *pool, uint64_t reserved_pa, bool guarded, void (*flush)(void *ctx))
{
	if ((reserved_pa & (PVR_POOL_PAGE - 1)) != 0 || reserved_pa >= PVR_MMU_PA_LIMIT ||
	    PVR71_RAW_SIZE > PVR_MMU_PA_LIMIT - reserved_pa) {
		return PVR_MMU_BAD;
	}
	*m = (struct pvr_mmu){ .pool = pool, .flush = flush, .reserved_pa = reserved_pa, .root = pvr_pool_take(pool, 1) };
	if (m->root == 0) {
		return PVR_MMU_FULL;
	}
	if (guarded && (m->guarded = pvr_pool_take(pool, 1)) == 0) {
		(void)pvr_pool_give(pool, m->root, 1);
		m->root = 0;
		return PVR_MMU_FULL;
	}
	flush(pool->io->ctx);
	return PVR_MMU_OK;
}

static inline uint32_t
pvr_mmu_rd(const struct pvr_mmu *m, uint32_t off)
{
	return m->pool->io->rd32(m->pool->io->ctx, off);
}

static inline uint64_t
pvr_mmu_rd64(const struct pvr_mmu *m, uint32_t off)
{
	return (uint64_t)pvr_mmu_rd(m, off + 4) << 32 | pvr_mmu_rd(m, off);
}

/* the half with the valid bit last when the entry appears */
static inline void
pvr_mmu_set(const struct pvr_mmu *m, uint32_t off, uint64_t entry)
{
	const struct pvr_share_io *io = m->pool->io;

	io->wr32(io->ctx, off + 4, (uint32_t)(entry >> 32));
	m->flush(io->ctx);
	io->wr32(io->ctx, off, (uint32_t)entry);
}

/* ... and first when it goes */
static inline void
pvr_mmu_clear(const struct pvr_mmu *m, uint32_t off)
{
	const struct pvr_share_io *io = m->pool->io;

	io->wr32(io->ctx, off, 0);
	m->flush(io->ctx);
	io->wr32(io->ctx, off + 4, 0);
}

/* the table page an entry leads to, as an offset; 0: not one of the pool's, so not written here */
static inline uint32_t
pvr_mmu_child(const struct pvr_mmu *m, uint64_t pa)
{
	const uint64_t off = pa - m->reserved_pa;

	if (pa < m->reserved_pa || off >= PVR71_RAW_SIZE || (off & (PVR_POOL_PAGE - 1)) != 0 ||
	    off / PVR_POOL_PAGE < m->pool->first || off / PVR_POOL_PAGE >= m->pool->end ||
	    !pvr_pool_is_used(m->pool, (uint32_t)off / PVR_POOL_PAGE)) {
		return 0;
	}
	return (uint32_t)off;
}

/* where the entry for `va` is: in the first catalogue, or for the lists of pages in the second when there is one */
static inline uint32_t
pvr_mmu_pc_at(const struct pvr_mmu *m, uint64_t va)
{
	const uint32_t root = m->guarded != 0 && va - PVR_MMU_PAGES_BASE < PVR_MMU_PM_SIZE ? m->guarded : m->root;

	return root + (uint32_t)(va >> PVR_MMU_PC_SHIFT) * 4u;
}

static inline uint32_t
pvr_mmu_pd_at(uint32_t pd, uint64_t va)
{
	return pd + (uint32_t)((va >> PVR_MMU_PD_SHIFT) & (PVR_MMU_PD_ENTRIES - 1)) * 8u;
}

static inline uint32_t
pvr_mmu_pt_at(uint32_t pt, uint64_t va, uint32_t shift)
{
	return pt + (uint32_t)((va >> shift) & ((1u << (PVR_MMU_PD_SHIFT - shift)) - 1)) * 8u;
}

/* where the entry of `va`'s page is: 0 in *entry when no table leads there */
static inline int
pvr_mmu_find(const struct pvr_mmu *m, uint64_t va, uint32_t shift, uint32_t *entry)
{
	uint32_t pc, off;
	uint64_t pd;

	*entry = 0;
	if ((shift != 12 && shift != 14) || (va >> PVR_MMU_VA_BITS) != 0) {
		return PVR_MMU_BAD;
	}
	pc = pvr_mmu_rd(m, pvr_mmu_pc_at(m, va));
	if ((pc & PVR_MMU_VALID) == 0) {
		return PVR_MMU_OK;
	}
	if ((off = pvr_mmu_child(m, (uint64_t)(pc >> 4) << 12)) == 0) {
		return PVR_MMU_BROKEN;
	}
	pd = pvr_mmu_rd64(m, pvr_mmu_pd_at(off, va));
	if ((pd & PVR_MMU_VALID) == 0) {
		return PVR_MMU_OK;
	}
	if ((off = pvr_mmu_child(m, pd & PVR_MMU_TABLE_ADDRESS)) == 0) {
		return PVR_MMU_BROKEN;
	}
	*entry = pvr_mmu_pt_at(off, va, shift);
	return PVR_MMU_OK;
}

/* one page of the GPU's. What was mapped before is as it was unless this returns PVR_MMU_OK */
static inline int
pvr_mmu_map_page(struct pvr_mmu *m, uint64_t va, uint64_t pa, uint32_t shift, enum pvr_mmu_use use)
{
	const uint64_t entry = pa | PVR_MMU_WRITE_BACK | (use == PVR_MMU_READS ? PVR_MMU_READ_ONLY : 0) |
	    (use == PVR_MMU_CORE ? PVR_MMU_CORE_ONLY : 0) | PVR_MMU_VALID;
	void *const ctx = m->pool->io->ctx;
	uint32_t at, pc, pd, pt;
	int why;

	if ((shift != 12 && shift != 14) || ((va | pa) & ((1ull << shift) - 1)) != 0 || pa == 0 || pa >= PVR_MMU_PA_LIMIT) {
		return PVR_MMU_BAD;
	}
	if ((why = pvr_mmu_find(m, va, shift, &at)) != PVR_MMU_OK) {
		return why;
	}
	if (at != 0) {
		if ((pvr_mmu_rd(m, at) & PVR_MMU_VALID) != 0) {
			return PVR_MMU_TAKEN;
		}
		pvr_mmu_set(m, at, entry);
		m->flush(ctx);
		return PVR_MMU_OK;
	}
	/* no table there yet: built whole, then led to */
	if (m->tables >= pvr_pool_left(m->pool)) {
		return PVR_MMU_FULL;
	}
	pc = pvr_mmu_rd(m, pvr_mmu_pc_at(m, va));
	pd = (pc & PVR_MMU_VALID) != 0 ? pvr_mmu_child(m, (uint64_t)(pc >> 4) << 12) : pvr_pool_take(m->pool, 1);
	if (pd == 0) {
		return PVR_MMU_FULL;
	}
	pt = pvr_pool_take(m->pool, 1);
	if (pt == 0) {
		if ((pc & PVR_MMU_VALID) == 0) {
			(void)pvr_pool_give(m->pool, pd, 1);    /* nothing ever led to it */
		}
		return PVR_MMU_FULL;
	}
	m->tables += (pc & PVR_MMU_VALID) != 0 ? 1 : 2;
	pvr_mmu_set(m, pvr_mmu_pt_at(pt, va, shift), entry);
	m->flush(ctx);
	pvr_mmu_set(m, pvr_mmu_pd_at(pd, va), (m->reserved_pa + pt) | PVR_MMU_VALID);
	m->flush(ctx);
	if ((pc & PVR_MMU_VALID) == 0) {
		const uint32_t up = (uint32_t)((m->reserved_pa + pd) >> 12) << 4 | (uint32_t)PVR_MMU_VALID;
		m->pool->io->wr32(ctx, pvr_mmu_pc_at(m, va), up);
		if (m->guarded != 0 && va - PVR_MMU_KEEPS_BASE < PVR_MMU_PM_SIZE) {
			m->pool->io->wr32(ctx, m->guarded + (uint32_t)(va >> PVR_MMU_PC_SHIFT) * 4u, up);
		}
		m->flush(ctx);
	}
	return PVR_MMU_OK;
}

/* the entries of [va, va + len) cleared, those that are there; how many were */
static inline uint32_t
pvr_mmu_unmap(struct pvr_mmu *m, uint64_t va, uint64_t len, uint32_t shift)
{
	uint32_t at, n = 0;

	if (shift != 12 && shift != 14) {
		return 0;
	}
	for (uint64_t off = 0; off < len; off += 1ull << shift) {
		if (pvr_mmu_find(m, va + off, shift, &at) == PVR_MMU_OK && at != 0 && (pvr_mmu_rd(m, at) & PVR_MMU_VALID) != 0) {
			pvr_mmu_clear(m, at);
			n++;
		}
	}
	m->flush(m->pool->io->ctx);
	return n;
}

/* memory of `len` bytes in one piece. All of it, or none: what had been done of it is cleared again (and may
 * already be remembered by the GPU, like anything unmapped) */
static inline int
pvr_mmu_map(struct pvr_mmu *m, uint64_t va, uint64_t pa, uint64_t len, uint32_t shift, enum pvr_mmu_use use)
{
	if ((shift != 12 && shift != 14) || len == 0 || ((va | pa | len) & ((1ull << shift) - 1)) != 0 ||
	    va >= (1ull << PVR_MMU_VA_BITS) || len > (1ull << PVR_MMU_VA_BITS) - va ||
	    pa >= PVR_MMU_PA_LIMIT || len > PVR_MMU_PA_LIMIT - pa) {
		return PVR_MMU_BAD;
	}
	for (uint64_t off = 0; off < len; off += 1ull << shift) {
		const int why = pvr_mmu_map_page(m, va + off, pa + off, shift, use);
		if (why != PVR_MMU_OK) {
			(void)pvr_mmu_unmap(m, va, off, shift);
			return why;
		}
	}
	return PVR_MMU_OK;
}

/* the memory behind a GPU address, as the GPU would find it; 0: none */
static inline uint64_t
pvr_mmu_walk(const struct pvr_mmu *m, uint64_t va, uint32_t shift)
{
	uint32_t at;
	uint64_t entry;

	if (pvr_mmu_find(m, va, shift, &at) != PVR_MMU_OK || at == 0) {
		return 0;
	}
	entry = pvr_mmu_rd64(m, at);
	return (entry & PVR_MMU_VALID) == 0 ? 0 : (entry & PVR_MMU_PAGE_ADDRESS & ~((1ull << shift) - 1)) | (va & ((1ull << shift) - 1));
}

/* every table given back. Only when no context of this address space is left with the firmware */
static inline void
pvr_mmu_destroy(struct pvr_mmu *m)
{
	if (m->root == 0) {
		return;
	}
	for (uint32_t i = 0; i < 1u << (PVR_MMU_VA_BITS - PVR_MMU_PC_SHIFT); i++) {
		const uint32_t pc = pvr_mmu_rd(m, pvr_mmu_pc_at(m, (uint64_t)i << PVR_MMU_PC_SHIFT));
		const uint32_t pd = (pc & PVR_MMU_VALID) != 0 ? pvr_mmu_child(m, (uint64_t)(pc >> 4) << 12) : 0;
		for (uint32_t k = 0; pd != 0 && k < PVR_MMU_PD_ENTRIES; k++) {
			const uint64_t e = pvr_mmu_rd64(m, pd + k * 8u);
			const uint32_t pt = (e & PVR_MMU_VALID) != 0 ? pvr_mmu_child(m, e & PVR_MMU_TABLE_ADDRESS) : 0;
			if (pt != 0) {
				(void)pvr_pool_give(m->pool, pt, 1);
			}
		}
		if (pd != 0) {
			(void)pvr_pool_give(m->pool, pd, 1);
		}
	}
	(void)pvr_pool_give(m->pool, m->root, 1);
	if (m->guarded != 0) {
		(void)pvr_pool_give(m->pool, m->guarded, 1);
	}
	m->root = m->guarded = m->tables = 0;
}

#endif /* _HAKIOS_PVR_MMU_H_ */
