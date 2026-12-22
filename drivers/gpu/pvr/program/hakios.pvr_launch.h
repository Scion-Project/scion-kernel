/* SPDX-License-Identifier: MIT-0 */
/*
 * How the shaders of a picture are started on a PowerVR 71.x core: the small programs (hakios.pvr_pds.h) that fill a
 * vertex's inputs, a shader's shared registers and a fragment's coefficients, and the record that names the last
 * three for a fragment. Plain C with no kernel headers (tools/pvr_graphics_test.c).
 *
 * Every maker here writes one piece of the PDS heap: data, and behind it, at the next multiple of 16 bytes, code. It
 * says how long both are in struct pvr_piece. A piece starts at a multiple of 16 bytes.
 *
 * Source: measured on the programs the stock driver writes for shaders of this project's own.
 */
#ifndef _HAKIOS_PVR_LAUNCH_H_
#define _HAKIOS_PVR_LAUNCH_H_

#include "hakios.pvr_pds.h"

#include <stdbool.h>
#include <stdint.h>

#define PVR_PDS_LOAD            0u              /* pvr_pds_out(): memory into shared registers */
#define PVR_PDS_COEFFICIENT     4u              /* ... coefficients of a fragment are worked out; `with` counts pairs of words */

struct pvr_piece {
	uint32_t data_words;            /* that are used; the code is at pvr_piece_code() */
	uint32_t words;                 /* data and code */
};

/* where the code is, in words */
static inline uint32_t
pvr_piece_code(const struct pvr_piece *p)
{
	return (p->data_words + 3) & ~3u;
}

static inline struct pvr_piece
pvr_piece_make(uint32_t *w, uint32_t data_words, const uint32_t *code, uint32_t n)
{
	struct pvr_piece p = { .data_words = data_words };
	const uint32_t at = pvr_piece_code(&p);

	for (uint32_t i = data_words; i < at; i++) {
		w[i] = 0;
	}
	for (uint32_t i = 0; i < n; i++) {
		w[at + i] = code[i];
	}
	p.words = at + n;
	return p;
}

/* -- shared registers -- */

#define PVR_LOADS_MOST          4u
#define PVR_LOAD_REGISTERS      64u             /* that one load fills; a longer one is made of several */
#define PVR_SHARED_PIECE_WORDS  (4 * PVR_LOADS_MOST + PVR_LOADS_MOST)

struct pvr_load {
	uint64_t va;                    /* a multiple of 4 */
	uint32_t first, count;          /* registers */
};

/* n: 1 to PVR_LOADS_MOST, each of 1 to PVR_LOAD_REGISTERS */
static inline struct pvr_piece
pvr_shared_piece(uint32_t w[PVR_SHARED_PIECE_WORDS], const struct pvr_load *load, uint32_t n)
{
	uint32_t code[PVR_LOADS_MOST], words = 0;

	/* two and two: address, both controls, address */
	for (uint32_t i = 0; i < n; i++) {
		const uint32_t pair = i / 2 * 6, address = pair + (i & 1) * 4, control = pair + 2 + (i & 1);

		w[address] = (uint32_t)load[i].va;
		w[address + 1] = (uint32_t)(load[i].va >> 32);
		w[control] = (i + 1 == n ? 1u << 31 : 0) | 1u << 28 | load[i].first << 13 | load[i].count;
		if ((i & 1) == 0) {
			w[control + 1] = 0;
		}
		code[i] = pvr_pds_out((enum pvr_pds_out)PVR_PDS_LOAD, address, control, i + 1 == n ? PVR_PDS_LAST : 0);
		words = address + 2 > control + 1 ? address + 2 : control + 1;
	}
	return pvr_piece_make(w, words, code, n);
}

/* -- a vertex -- */

/* The core puts the draw's first vertex and first instance in front of the program's data, with two words nobody uses:
 * the code finds a piece's data four places on */
#define PVR_VERTEX_BEFORE       4u
#define PVR_VERTEX_NUMBERS      PVR_PDS_CONSTANTS       /* the vertex's and the instance's, with the first ones added */
#define PVR_VERTEX_PIECE_WORDS  11u

/* shader, temps: as for pvr_pds_shader(). bases: inputs 2 and 3 are the draw's first vertex and first instance */
static inline struct pvr_piece
pvr_vertex_piece(uint32_t w[PVR_VERTEX_PIECE_WORDS], uint32_t shader, uint32_t temps, bool bases)
{
	const uint64_t start = pvr_pds_shader(shader, temps);
	uint32_t code[3], n = 0;

	w[0] = pvr_pds_inputs(0, !bases);
	w[1] = 0;
	w[2] = (uint32_t)start;
	w[3] = (uint32_t)(start >> 32);
	w[4] = pvr_pds_inputs(2, 1);
	code[n++] = pvr_pds_out(PVR_PDS_INPUTS, PVR_VERTEX_NUMBERS, PVR_VERTEX_BEFORE, 0);
	if (bases) {
		code[n++] = pvr_pds_out(PVR_PDS_INPUTS, 0, PVR_VERTEX_BEFORE + 4, 0);
	}
	code[n++] = pvr_pds_out(PVR_PDS_SHADER, PVR_VERTEX_BEFORE + 2, PVR_VERTEX_BEFORE + 1, PVR_PDS_LAST | PVR_PDS_TASK);
	return pvr_piece_make(w, bases ? 5 : 4, code, n);
}

/* how many inputs it is given: what pvr_vdm_vertices() wants to know */
static inline uint32_t
pvr_vertex_inputs(bool bases)
{
	return bases ? 4 : 2;
}

/* -- a fragment -- */

/* The code that starts a fragment shader is at a fixed place, 32 bytes on. samples: once for each sample */
#define PVR_FRAGMENT_PIECE_WORDS 9u

static inline struct pvr_piece
pvr_fragment_piece(uint32_t w[PVR_FRAGMENT_PIECE_WORDS], uint32_t shader, uint32_t temps, bool samples)
{
	const uint64_t start = pvr_pds_shader(shader, temps);

	w[0] = (uint32_t)start;
	w[1] = (uint32_t)(start >> 32) | samples;
	for (uint32_t i = 2; i < 8; i++) {
		w[i] = 0;
	}
	w[8] = pvr_pds_out(PVR_PDS_SHADER, 0, 2, PVR_PDS_LAST);
	return (struct pvr_piece){ .data_words = 8, .words = 9 };
}

/* what a coefficient is made from */
enum pvr_coefficient {
	PVR_COEFFICIENT_OVER_W, PVR_COEFFICIENT_DEPTH, PVR_COEFFICIENT_PRIMITIVE, PVR_COEFFICIENT_POINT,
	PVR_COEFFICIENT_SMOOTH, PVR_COEFFICIENT_FLAT, PVR_COEFFICIENT_LINEAR
};

/* one step of the program: up to four of the words a vertex gave behind its place, or one of the others */
struct pvr_iterate {
	enum pvr_coefficient what;
	uint8_t from;                   /* the first word behind the vertex's place; SMOOTH, FLAT and LINEAR */
	uint8_t count;                  /* 1 to 4; POINT: 2; the rest 1 */
	uint8_t to;                     /* the first coefficient */
};

#define PVR_ITERATES_MOST       40u
#define PVR_ITERATES_WORDS      (3 * PVR_ITERATES_MOST)

static inline uint32_t
pvr_iterate_source(const struct pvr_iterate *i, bool depth)
{
	/* in halves: 1 / w, the depth if the shader reads it, and the vertex's words */
	const uint32_t at = 2 * (1u + depth + i->from), parts = (uint32_t)(i->count - 1) << 18;

	switch (i->what) {
	case PVR_COEFFICIENT_OVER_W:
		return 0x03000000u;
	case PVR_COEFFICIENT_DEPTH:
		return 0x03000202u;
	case PVR_COEFFICIENT_PRIMITIVE:
		return 0x04000000u;
	case PVR_COEFFICIENT_POINT:
		return 0x03800000u | parts;
	case PVR_COEFFICIENT_SMOOTH:
		return 0x03010000u | parts | at << 8 | at;
	case PVR_COEFFICIENT_LINEAR:
		return 0x03000000u | parts | at << 8 | at;
	case PVR_COEFFICIENT_FLAT:
		break;
	}
	return parts | at << 8 | at;
}

/* n: 1 to PVR_ITERATES_MOST */
static inline struct pvr_piece
pvr_iterate_piece(uint32_t w[PVR_ITERATES_WORDS], const struct pvr_iterate *step, uint32_t n)
{
	struct pvr_piece p = { .data_words = 2 * n };
	const uint32_t code = pvr_piece_code(&p);
	bool depth = false;

	for (uint32_t i = 0; i < n; i++) {
		depth |= step[i].what == PVR_COEFFICIENT_DEPTH;
	}
	w[code - 2] = w[code - 1] = 0;          /* if they are not a step's, and then the loop writes them */
	for (uint32_t i = 0; i < n; i++) {
		const bool last = i + 1 == n;

		w[2 * i] = pvr_iterate_source(&step[i], depth);
		w[2 * i + 1] = (last ? 1u << 31 : 0) | (uint32_t)step[i].to << 22;
		w[code + i] = pvr_pds_out((enum pvr_pds_out)PVR_PDS_COEFFICIENT, 2 * i, i, last ? PVR_PDS_LAST : 0);
	}
	p.words = code + n;
	return p;
}

/* -- a fragment's record -- */

#define PVR_RECORD_WORDS        4u
#define PVR_RECORD_BYTES        16u

struct pvr_record {
	uint32_t launch;                /* where pvr_fragment_piece()'s is: an offset in the PDS heap */
	uint32_t shared_code;           /* the code of pvr_shared_piece()'s; its data is in the state block */
	uint32_t shared_data_words, shared_registers;           /* 0 without */
	uint32_t iterate, iterate_data_words;                   /* pvr_iterate_piece()'s; 0 words without */
	uint32_t coefficients;
	bool vertex_shares;             /* the vertex shader of the draw has shared registers */
	bool decides;                   /* the shader says which samples it covers, or that there is no fragment */
	bool many;                      /* more than one sample a pixel */
};

static inline void
pvr_record_make(uint32_t w[PVR_RECORD_WORDS], const struct pvr_record *r)
{
	const bool shares = r->shared_registers != 0;

	/* bit 31: what it means is not known; it is there when the fragment shader has shared registers and the vertex
	 * shader has none */
	w[0] = r->launch >> 4 | (shares && !r->vertex_shares ? 1u << 31 : 0);
	w[1] = shares ? r->shared_code >> 4 : 0;
	w[2] = (r->shared_registers + 63) / 64 << 27 | (r->iterate_data_words + 3) / 4 << 22 | (r->coefficients + 3) / 4 << 10 |
	    (r->decides ? 0x200u : r->many ? 0 : 0x100u) | (r->shared_data_words + 3) / 4;
	w[3] = r->iterate_data_words != 0 ? r->iterate : 0;
}

#endif /* _HAKIOS_PVR_LAUNCH_H_ */
