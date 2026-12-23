/* SPDX-License-Identifier: MIT-0 */
/*
 * What a PowerVR 71.x core draws: a list of pairs of words, read in order by the unit that fetches vertices. Every
 * draw says which small program starts its vertices, what they are put together to, and where its numbers are; what is
 * said about states (hakios.pvr_ppp.h) and rectangles holds until it is said again. Plain C with no kernel headers
 * (tools/pvr_graphics_test.c).
 *
 * A pair that names memory has the address's bits 2 to 33 in the first word and the rest in the low byte of the second.
 * Each function here writes at `p` and returns where the next pair goes; PVR_VDM_DRAW_WORDS is the most one draw takes.
 *
 * Source: measured. The stock driver was given one draw with one setting changed at a time and its lists were compared.
 */
#ifndef _HAKIOS_PVR_VDM_H_
#define _HAKIOS_PVR_VDM_H_

#include <stdbool.h>
#include <stdint.h>

#define PVR_VDM_DRAW_WORDS      40u             /* with everything that can be said before a draw */
#define PVR_VDM_TILE            32u             /* pixels: a tile's side */
#define PVR_VDM_SHARED_UNIT     64u             /* shared registers come in sixty-fours */
#define PVR_VDM_OUTPUTS_FEWEST  4u              /* a vertex is at least a place */
#define PVR_VDM_OUTPUTS_MOST    127u

enum pvr_primitive {
	PVR_POINTS, PVR_LINES, PVR_LINE_STRIP, PVR_TRIANGLES, PVR_TRIANGLE_STRIP,
	PVR_PRIMITIVES
};

/* a small program where it is: offsets in the PDS heap, multiples of 16, and how many words of data it has */
struct pvr_small {
	uint32_t code, data, data_words;
};

/*
 * What is where in the memory a draw names: two words for each thing, the first how many words on it starts, the second
 * what it is. A draw with indices has two things in one piece of memory (pvr_vdm_indexed()); when its arguments are in a
 * buffer of the caller's, it is told in two halves, the indices first and then the arguments. The words are the same for
 * every list and stand at multiples of 8 bytes.
 */
#define PVR_VDM_LINK_WORDS      4u
#define PVR_VDM_INDICES_WORDS   4u

enum pvr_link {
	PVR_LINK_PLAIN,                 /* pvr_vdm_numbers(), or arguments of the caller's */
	PVR_LINK_INDEXED,               /* pvr_vdm_indexed() */
	PVR_LINK_INDICES,               /* pvr_vdm_indices(): the first half */
	PVR_LINK_ARGUMENTS,             /* ... and the second: count, instances, first index, base vertex, first instance */
	PVR_LINKS
};

static inline void
pvr_vdm_link(uint32_t w[PVR_VDM_LINK_WORDS], enum pvr_link link)
{
	static const uint32_t words[PVR_LINKS][PVR_VDM_LINK_WORDS] = {
		[PVR_LINK_PLAIN] = { 0, 0x10000000u }, [PVR_LINK_INDEXED] = { 0, 0, PVR_VDM_INDICES_WORDS, 0x20000000u },
		[PVR_LINK_INDICES] = { 0 }, [PVR_LINK_ARGUMENTS] = { 0, 0x20000000u },
	};

	for (uint32_t i = 0; i < PVR_VDM_LINK_WORDS; i++) {
		w[i] = words[link][i];
	}
}

/* what a draw names: four words, as Metal has them for a draw whose numbers are in a buffer */
#define PVR_VDM_NUMBERS_WORDS   4u
struct pvr_numbers {
	uint32_t count, instances, first, first_instance;
};

static inline void
pvr_vdm_numbers(uint32_t w[PVR_VDM_NUMBERS_WORDS], const struct pvr_numbers *n)
{
	w[0] = n->count; w[1] = n->instances; w[2] = n->first; w[3] = n->first_instance;
}

/* ... of one with indices of 2 or 4 bytes, `bytes` of them at `va`: these first, and then the draw's own */
#define PVR_VDM_INDEXED_WORDS   9u
struct pvr_indices {
	uint64_t va;
	uint32_t bytes;
	bool wide;
};

static inline void
pvr_vdm_indices(uint32_t w[PVR_VDM_INDICES_WORDS], const struct pvr_indices *i)
{
	w[0] = (uint32_t)i->va; w[1] = (uint32_t)(i->va >> 32); w[2] = i->bytes; w[3] = i->wide;
}

static inline void
pvr_vdm_indexed(uint32_t w[PVR_VDM_INDEXED_WORDS], const struct pvr_indices *i, const struct pvr_numbers *n, int32_t base)
{
	pvr_vdm_indices(w, i);
	w[4] = n->count; w[5] = n->instances; w[6] = n->first; w[7] = (uint32_t)base; w[8] = n->first_instance;
}

/* -- pairs -- */

static inline uint32_t *
pvr_vdm_pair(uint32_t *p, uint32_t a, uint32_t b)
{
	p[0] = a;
	p[1] = b;
	return p + 2;
}

static inline uint32_t *
pvr_vdm_name(uint32_t *p, uint64_t va, uint32_t what)
{
	return pvr_vdm_pair(p, (uint32_t)(va >> 2), what | (uint32_t)(va >> 34));
}

/* pixels from the left and the top, x1 and y1 the first ones outside: nothing is drawn there. The core wants to know the
 * rectangle of the viewport as well */
struct pvr_rectangle {
	uint16_t x0, y0, x1, y1;
};

static inline uint32_t *
pvr_vdm_rectangles(uint32_t *p, const struct pvr_rectangle *scissor, const struct pvr_rectangle *viewport)
{
	p = pvr_vdm_pair(p, 0, 0x09000000u);
	p = pvr_vdm_pair(p, (uint32_t)scissor->x1 << 16 | scissor->x0, (uint32_t)scissor->y1 << 16 | scissor->y0);
	p = pvr_vdm_pair(p, 1, 0x09000000u);
	return pvr_vdm_pair(p, (uint32_t)viewport->x1 << 16 | viewport->x0, (uint32_t)viewport->y1 << 16 | viewport->y0);
}

/* added to how deep a triangle is, if its state says so: three floats' bits */
static inline uint32_t *
pvr_vdm_bias(uint32_t *p, uint32_t constant, uint32_t slope, uint32_t clamp)
{
	p = pvr_vdm_pair(p, constant, 0x07000000u);
	return pvr_vdm_pair(p, clamp, slope);
}

/* which samples of a pixel are drawn to: a bit for each. The second pair makes the core take the rectangles, the bias and
 * the samples said since the last one, so this comes behind any of them */
static inline uint32_t *
pvr_vdm_samples(uint32_t *p, uint32_t mask)
{
	p = pvr_vdm_pair(p, mask, 0x08000000u);
	return pvr_vdm_pair(p, 3, 0x0a000000u);
}

/* the program that fills the vertex shader's shared registers, `registers` of them */
static inline uint32_t *
pvr_vdm_shared(uint32_t *p, const struct pvr_small *s, uint32_t registers)
{
	p = pvr_vdm_pair(p, 0x08000000u, 0x04800000u);
	p = pvr_vdm_pair(p, s->code >> 4, (registers + PVR_VDM_SHARED_UNIT - 1) / PVR_VDM_SHARED_UNIT << 16 | (s->data_words + 3) / 4 << 1);
	return pvr_vdm_pair(p, s->data, 0);
}

/* a state block (hakios.pvr_ppp.h) of `words` */
static inline uint32_t *
pvr_vdm_state(uint32_t *p, uint64_t va, uint32_t words)
{
	return pvr_vdm_name(p, va, 0x01000000u | words << 14);
}

/* the last: a block pvr_ppp_end() made */
static inline uint32_t *
pvr_vdm_end(uint32_t *p, uint64_t va)
{
	return pvr_vdm_state(p, va, 3);
}

/*
 * How many vertices the core remembers so as not to work them out again, and how many go to the shader processors
 * together. The two depend on how many words a vertex gives, and on nothing else; this is what the stock driver says for
 * each number of words, read off its lists. More than there is room for locks the core up, long shaders first (found on
 * phones by the FreePVR project, Mesa pull request 327 of github.com/freesilicon/mesa).
 */
struct pvr_batch {
	uint8_t outputs;                /* for this many words and fewer, down to the row before */
	uint8_t remembered;             /* fours; 0: 128, which is the most */
	uint8_t together;               /* one less */
};

/* outputs: PVR_VDM_OUTPUTS_FEWEST to PVR_VDM_OUTPUTS_MOST */
static inline struct pvr_batch
pvr_vdm_batch(uint32_t outputs)
{
	static const struct pvr_batch rows[] = {
		{ 4, 0, 127 }, { 5, 30, 63 }, { 6, 27, 63 }, { 7, 25, 63 }, { 8, 23, 63 }, { 9, 21, 63 },
		{ 10, 20, 63 }, { 11, 19, 63 }, { 12, 18, 63 }, { 13, 17, 63 }, { 14, 16, 63 }, { 15, 15, 59 },
		{ 16, 14, 55 }, { 17, 13, 63 }, { 18, 13, 51 }, { 19, 12, 63 }, { 20, 12, 47 }, { 21, 11, 63 },
		{ 22, 11, 43 }, { 23, 10, 63 }, { 25, 10, 39 }, { 27, 9, 63 }, { 29, 9, 35 }, { 31, 8, 63 },
		{ 33, 8, 31 }, { 36, 7, 55 }, { 38, 7, 27 }, { 43, 6, 47 }, { 46, 6, 23 }, { 52, 5, 39 },
		{ 56, 5, 19 }, { 59, 4, 63 }, { 67, 4, 31 }, { 71, 4, 15 }, { 75, 3, 59 }, { 80, 3, 47 },
		{ 91, 3, 23 }, { 97, 3, 11 }, { 99, 2, 63 }, { 107, 2, 47 }, { 115, 2, 39 }, { 123, 2, 31 },
		{ 127, 2, 15 }
	};
	uint32_t i = 0;

	while (rows[i].outputs < outputs && i + 1 < sizeof(rows) / sizeof(rows[0])) {
		i++;
	}
	return rows[i];
}

/* what starts the vertices. outputs: the words each gives. inputs: registers it is given */
static inline uint32_t *
pvr_vdm_vertices(uint32_t *p, const struct pvr_small *s, uint32_t outputs, uint32_t inputs)
{
	const struct pvr_batch b = pvr_vdm_batch(outputs);

	p = pvr_vdm_pair(p, 0x08000000u | outputs << 19 | (uint32_t)b.remembered << 2, 0x04020000u | (uint32_t)b.together << 9);
	/* four words of the draw's own are in front of the program's data (PVR_VERTEX_BEFORE) */
	p = pvr_vdm_pair(p, 0x10000000u | s->code >> 4, (inputs + 1) / 2 << 22 | (s->data_words + 4 + 3) / 4 << 1);
	return pvr_vdm_pair(p, s->data, 0);
}

/* what the vertices are put together to. numbered: fragments ask for the primitive's number. restart: the index that is
 * none, 0 for a draw without one */
static inline uint32_t *
pvr_vdm_primitive(uint32_t *p, enum pvr_primitive kind, bool numbered, uint32_t restart)
{
	static const uint32_t shape[PVR_PRIMITIVES] = { 0x80, 0x80080, 0x100080, 0x200080, 0x280080 };

	return pvr_vdm_pair(p, shape[kind] | (numbered ? 0x100u : 0) | restart << 23,
	    0x06000000u | (restart != 0 ? 0xffu : 0) | (restart > 0xffffu ? 0xffff00u : 0));
}

/* at: where pvr_vdm_link()'s words for `link` are. numbers: where what they tell of is */
static inline uint32_t *
pvr_vdm_draw(uint32_t *p, enum pvr_primitive kind, enum pvr_link link, uint64_t at, uint64_t numbers)
{
	/* how many vertices go to one of the core's two halves before it is the other's turn: whole primitives */
	static const uint32_t turn[PVR_PRIMITIVES] = { 0x100, 0x100, 0xfc, 0xfc, 0xf8 };

	/* one thing or two */
	p = pvr_vdm_pair(p, (uint32_t)(at >> 3), (link == PVR_LINK_INDEXED ? 0x01000000u : 0x00800000u) | (uint32_t)(at >> 35));
	return pvr_vdm_name(p, numbers, turn[kind] << 16);
}

/* -- where the list is -- */

/*
 * A list is in pieces, each a part of the lists' heap (PVR_HEAP_LISTS_BASE) of its own, and a table in the general heap
 * names them in order. The stock driver makes its pieces 2 KiB long, at multiples of that; one of 65536 pairs and more
 * locks the core up (Mesa pull request 301 of github.com/freesilicon/mesa). A pair that has more behind it, up to
 * pvr_vdm_draw()'s two, is not cut off from that.
 */
#define PVR_VDM_PIECE_PAIRS     256u
#define PVR_VDM_PIECE_BYTES     2048u
#define PVR_VDM_ENTRY_WORDS     2u              /* of the table, for each piece */

/* offset: in the lists' heap */
static inline void
pvr_vdm_entry(uint32_t w[PVR_VDM_ENTRY_WORDS], uint32_t offset, uint32_t pairs)
{
	w[0] = offset >> 3;
	w[1] = pairs;
}

#define PVR_VDM_COUNT_WORDS     4u

static inline void
pvr_vdm_count(uint32_t w[PVR_VDM_COUNT_WORDS], uint32_t pieces)
{
	w[0] = w[1] = 0;
	w[2] = pieces;
	w[3] = 0;
}

/* what a job names: where the table is, and where pvr_vdm_count()'s words are; all three in the general heap */
#define PVR_VDM_ROOT_WORDS      8u

static inline void
pvr_vdm_root(uint32_t w[PVR_VDM_ROOT_WORDS], uint64_t table, uint64_t count)
{
	w[0] = (uint32_t)(table >> 3);
	w[1] = 0x2000u | (uint32_t)(table >> 35);
	w[2] = (uint32_t)count;
	w[3] = 0x10000u | (uint32_t)(count >> 32);
	w[4] = w[5] = w[6] = w[7] = 0;
}

#endif /* _HAKIOS_PVR_VDM_H_ */
