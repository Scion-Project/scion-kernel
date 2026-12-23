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

/* the pieces of memory the pairs name: words the same for every list, a multiple of 8 bytes */
#define PVR_VDM_LINK_WORDS      4u

static inline void
pvr_vdm_link_plain(uint32_t w[PVR_VDM_LINK_WORDS])
{
	w[0] = 0; w[1] = 0x10000000u; w[2] = 0; w[3] = 0;
}

static inline void
pvr_vdm_link_indexed(uint32_t w[PVR_VDM_LINK_WORDS])
{
	w[0] = 0; w[1] = 0; w[2] = 4; w[3] = 0x20000000u;
}

/* only the indices: the rest of the draw is in memory the GPU may have written */
static inline void
pvr_vdm_link_indices(uint32_t w[PVR_VDM_LINK_WORDS])
{
	w[0] = 0; w[1] = 0; w[2] = 0; w[3] = 0x20000000u;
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
#define PVR_VDM_INDICES_WORDS   4u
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

/* which samples of a pixel are drawn to; every list starts with this */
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
 * How many vertices go to the shader processors together, and how many the core remembers so as not to work them out
 * again. The two depend on how many words a vertex gives, and on nothing else; this is what the stock driver says for
 * each number of words, read off its lists.
 */
struct pvr_batch {
	uint8_t outputs;                /* for this many words and fewer, down to the row before */
	uint8_t vertices, remembered;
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

	p = pvr_vdm_pair(p, 0x08000000u | outputs << 19 | (uint32_t)b.vertices << 2, 0x04020000u | (uint32_t)b.remembered << 9);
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

/* link: where the words of one of the pvr_vdm_link_ functions are. numbers: where the draw's own are */
static inline uint32_t *
pvr_vdm_draw(uint32_t *p, enum pvr_primitive kind, uint64_t link, bool indexed, uint64_t numbers)
{
	/* how many vertices go to one of the core's two halves before it is the other's turn: whole primitives */
	static const uint32_t turn[PVR_PRIMITIVES] = { 0x100, 0x100, 0xfc, 0xfc, 0xf8 };

	p = pvr_vdm_pair(p, (uint32_t)(link >> 3), (indexed ? 0x01000000u : 0x00800000u) | (uint32_t)(link >> 35));
	return pvr_vdm_name(p, numbers, turn[kind] << 16);
}

/* -- where the list is -- */

/* the list's own words: its place in its heap (PVR_HEAP_LIST_BASE) and how many pairs it has; then the root that names them,
 * both in the general heap. `one` is where the words 0, 0, 1, 0 are */
#define PVR_VDM_LIST_WORDS      2u
#define PVR_VDM_ROOT_WORDS      8u

static inline void
pvr_vdm_list(uint32_t w[PVR_VDM_LIST_WORDS], uint32_t offset, uint32_t pairs)
{
	w[0] = offset >> 3;
	w[1] = pairs;
}

static inline void
pvr_vdm_root(uint32_t w[PVR_VDM_ROOT_WORDS], uint64_t list, uint64_t one)
{
	w[0] = (uint32_t)(list >> 3);
	w[1] = 0x2000u | (uint32_t)(list >> 35);
	w[2] = (uint32_t)one;
	w[3] = 0x10000u | (uint32_t)(one >> 32);
	w[4] = w[5] = w[6] = w[7] = 0;
}

#endif /* _HAKIOS_PVR_VDM_H_ */
