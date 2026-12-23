/* SPDX-License-Identifier: MIT-0 */
/*
 * The first picture a PowerVR 71.x core draws for a kernel: an orange triangle on blue, straight into an image in rows,
 * and a look at every pixel of it afterwards. Everything a picture needs is laid out here from the pieces in
 * drivers/gpu/pvr/program; what a program's pictures are made of (pvr-metal/stream) has the same parts. Plain C with no
 * kernel headers and no floats (tools/pvr_triangle_test.c).
 *
 * The three shaders were made with this project's own compiler (pvr-metal/compiler): one that gives the three corners by
 * their number, and one that gives one colour, used twice. What differs is in their shared registers.
 *
 *   shaders         the corners, the colour, and what stores a finished tile
 *   programs        what starts each of them and fills its registers
 *   records         the one that starts the triangle's colour
 *   lists           the one draw
 *   general         what the list names, the registers' values, and the list's root
 *
 * Every piece is a page of 16 KiB in its heap, and most of it stays as it was.
 */
#ifndef _HAKIOS_PVR_TRIANGLE_JOB_H_
#define _HAKIOS_PVR_TRIANGLE_JOB_H_

#include <stdbool.h>
#include <stdint.h>
#include "hakios.pvr_heap.h"
#include "hakios.pvr_launch.h"
#include "hakios.pvr_pass.h"
#include "hakios.pvr_ppp.h"
#include "hakios.pvr_target.h"
#include "hakios.pvr_user.h"
#include "hakios.pvr_vdm.h"

/* in the order of enum pvr_user_heap */
#define PVR_TRIANGLE_PIECES     5u
#define PVR_TRIANGLE_PIECE      0x4000u

/* four bytes a pixel: blue, green, red and what is not seen */
struct pvr_triangle_target {
	uint64_t va;                    /* a multiple of 256 */
	uint32_t width, height;         /* 32 and more, up to PVR_PASS_SIDE_MOST */
	uint32_t stride;                /* pixels from one row to the next, even */
};

struct pvr_triangle_memory {
	uint64_t va[PVR_TRIANGLE_PIECES];
	void (*put)(void *ctx, uint32_t piece, uint32_t off, uint32_t word);
	void *ctx;
};

/* where things are in their piece */
enum {
	PVR_TRIANGLE_ROOT = 0x00, PVR_TRIANGLE_COUNT = 0x20, PVR_TRIANGLE_TABLE = 0x30, PVR_TRIANGLE_LINK = 0x40,
	PVR_TRIANGLE_NUMBERS = 0x50, PVR_TRIANGLE_END = 0x60, PVR_TRIANGLE_STATE = 0x80, PVR_TRIANGLE_REGISTERS = 0x100,

	PVR_TRIANGLE_LOAD = 0x00, PVR_TRIANGLE_LOADS = 0x10, PVR_TRIANGLE_VERTEX = 0x40, PVR_TRIANGLE_FRAGMENT = 0x80,
	PVR_TRIANGLE_START = 0xb0, PVR_TRIANGLE_STORE = 0xe0,

	PVR_TRIANGLE_CORNERS = 0x00, PVR_TRIANGLE_COLOUR = 0x80, PVR_TRIANGLE_TILE = 0xc0,
};

/* whose registers */
enum pvr_triangle_who { PVR_TRIANGLE_OF_CORNERS, PVR_TRIANGLE_OF_ORANGE, PVR_TRIANGLE_OF_BLUE, PVR_TRIANGLE_WHO };

#define PVR_TRIANGLE_TEMPS      2u              /* both shaders */
#define PVR_TRIANGLE_SHARED     2u              /* registers, all three */

static inline void
pvr_triangle_put(const struct pvr_triangle_memory *m, enum pvr_user_heap piece, uint32_t off, const uint32_t *w, uint32_t n)
{
	for (uint32_t i = 0; i < n; i++) {
		m->put(m->ctx, piece, off + 4 * i, w[i]);
	}
}

static inline uint32_t
pvr_triangle_load(enum pvr_triangle_who who)
{
	return PVR_TRIANGLE_LOADS + 0x10u * (uint32_t)who;
}

static inline void
pvr_triangle_shaders(const struct pvr_triangle_memory *m, const struct pvr_store *store)
{
	/* corner 0 at (0, 3/4), 1 at (-3/4, -3/4), 2 at (3/4, -3/4) of a picture from -1 to 1, y up; depth 1/2 */
	static const uint32_t corners[] = {
		0x04068f3b, 0x80400800, 0x0406cf2f, 0x80400888, 0x0648b390, 0x01980c0e, 0x840e8a18, 0x065031a0, 0x0198240e,
		0x840e8a98, 0x0406cf3b, 0x80400800, 0x064c3180, 0x0198240e, 0x840e8a98, 0x81450c3a, 0x81c61cba, 0x0ca28e0f,
		0x80400888, 0x81c50d3a, 0x0482ce0f, 0x80400a08, 0x82060dba, 0x0000031c, 0x80200000
	};
	/* four half floats, for a pixel of four bytes with blue first */
	static const uint32_t colour[] = {
		0x800101dc, 0x04028e0b, 0x80400800, 0x0482ce1b, 0x80400800, 0x801264aa, 0x0000031c, 0x80040000
	};
	uint32_t tile[PVR_TILE_END_WORDS];

	_Static_assert(sizeof(corners) <= PVR_TRIANGLE_COLOUR && sizeof(colour) <= PVR_TRIANGLE_TILE - PVR_TRIANGLE_COLOUR, "they fit");
	pvr_triangle_put(m, PVR_USER_SHADERS, PVR_TRIANGLE_CORNERS, corners, sizeof(corners) / 4);
	pvr_triangle_put(m, PVR_USER_SHADERS, PVR_TRIANGLE_COLOUR, colour, sizeof(colour) / 4);
	pvr_triangle_put(m, PVR_USER_SHADERS, PVR_TRIANGLE_TILE, tile, pvr_tile_end(tile, store, 1));
}

/* what starts the shaders. shaders: where they are, as an offset in their heap */
static inline void
pvr_triangle_programs(const struct pvr_triangle_memory *m, uint32_t shaders)
{
	static const uint32_t value[PVR_TRIANGLE_WHO][PVR_TRIANGLE_SHARED] = {
		{ 0x3f400000, 0xbf400000 },     /* 3/4 and -3/4 */
		{ 0x38003c00, 0x3c003400 },     /* red 1, green 1/2, blue 1/4 */
		{ 0x30000000, 0x3c003800 },     /* red 0, green 1/8, blue 1/2 */
	};
	uint32_t w[PVR_VERTEX_PIECE_WORDS + PVR_FRAGMENT_PIECE_WORDS];

	pvr_triangle_put(m, PVR_USER_PROGRAMS, PVR_TRIANGLE_LOAD, w, pvr_shared_code(w, 1));
	for (uint32_t i = 0; i < PVR_TRIANGLE_WHO; i++) {
		const uint32_t at = PVR_TRIANGLE_REGISTERS + 0x10u * i;
		const struct pvr_load load = { .va = m->va[PVR_USER_GENERAL] + at, .first = 0, .count = PVR_TRIANGLE_SHARED };
		pvr_triangle_put(m, PVR_USER_GENERAL, at, value[i], PVR_TRIANGLE_SHARED);
		pvr_triangle_put(m, PVR_USER_PROGRAMS, pvr_triangle_load((enum pvr_triangle_who)i), w, pvr_shared_data(w, &load, 1));
	}
	pvr_triangle_put(m, PVR_USER_PROGRAMS, PVR_TRIANGLE_VERTEX, w,
	    pvr_vertex_piece(w, shaders + PVR_TRIANGLE_CORNERS, PVR_TRIANGLE_TEMPS, false).words);
	pvr_triangle_put(m, PVR_USER_PROGRAMS, PVR_TRIANGLE_FRAGMENT, w,
	    pvr_fragment_piece(w, shaders + PVR_TRIANGLE_COLOUR, PVR_TRIANGLE_TEMPS, false).words);
	pvr_triangle_put(m, PVR_USER_PROGRAMS, PVR_TRIANGLE_START, w,
	    pvr_background_piece(w, shaders + PVR_TRIANGLE_COLOUR, PVR_TRIANGLE_TEMPS, false, 1).words);
	pvr_triangle_put(m, PVR_USER_PROGRAMS, PVR_TRIANGLE_STORE, w, pvr_fragment_piece(w, shaders + PVR_TRIANGLE_TILE, 0, false).words);
}

/* how the triangle becomes fragments: its state, which names the record that starts their shader. How many words */
static inline uint32_t
pvr_triangle_state(const struct pvr_triangle_memory *m, uint32_t programs, const struct pvr_triangle_target *t)
{
	const struct pvr_record record = { .launch = programs + PVR_TRIANGLE_FRAGMENT, .shared_code = programs + PVR_TRIANGLE_LOAD,
		.shared_data_words = pvr_shared_data_words(1), .shared_registers = PVR_TRIANGLE_SHARED, .vertex_shares = true };
	const struct pvr_ppp state = { .shape = PVR_SHAPE_TRIANGLE, .seen = PVR_SEEN_OPAQUE, .depth = PVR_ALWAYS, .width = 16,
		.cull = PVR_CULL_NONE, .tile_x1 = (uint16_t)((t->width - 1) / PVR_VDM_TILE), .tile_y1 = (uint16_t)((t->height - 1) / PVR_VDM_TILE),
		.record = (uint32_t)(m->va[PVR_USER_RECORDS] - PVR_HEAP_RECORDS_BASE) / PVR_RECORD_BYTES,
		.shared_data = programs + pvr_triangle_load(PVR_TRIANGLE_OF_ORANGE) };
	/* all of the picture: its middle and halves of its sides, y the other way round, and depths from 0 to 1 */
	const uint32_t x = pvr_pass_float(t->width, 1, 1), y = pvr_pass_float(t->height, 1, 1);
	const uint32_t place[PVR_PPP_PLACE_WORDS] = { x, x, y, y | 1u << 31, 0, 0x3f800000 };
	uint32_t w[PVR_PPP_WORDS_MOST], n;

	pvr_record_make(w, &record);
	pvr_triangle_put(m, PVR_USER_RECORDS, 0, w, PVR_RECORD_WORDS);
	n = pvr_ppp_block_at(w, &state, place);
	pvr_triangle_put(m, PVR_USER_GENERAL, PVR_TRIANGLE_STATE, w, n);
	return n;
}

/* what the list names of its own, all in the general heap. pairs: how long the list is */
static inline void
pvr_triangle_root(const struct pvr_triangle_memory *m, const struct pvr_triangle_target *t, uint32_t pairs)
{
	const struct pvr_numbers three = { .count = 3, .instances = 1 };
	const uint64_t general = m->va[PVR_USER_GENERAL];
	uint32_t w[PVR_VDM_ROOT_WORDS];

	pvr_vdm_link(w, PVR_LINK_PLAIN);
	pvr_triangle_put(m, PVR_USER_GENERAL, PVR_TRIANGLE_LINK, w, PVR_VDM_LINK_WORDS);
	pvr_vdm_numbers(w, &three);
	pvr_triangle_put(m, PVR_USER_GENERAL, PVR_TRIANGLE_NUMBERS, w, PVR_VDM_NUMBERS_WORDS);
	pvr_ppp_end(w, (t->width + PVR_VDM_TILE - 1) / PVR_VDM_TILE, (t->height + PVR_VDM_TILE - 1) / PVR_VDM_TILE);
	pvr_triangle_put(m, PVR_USER_GENERAL, PVR_TRIANGLE_END, w, PVR_PPP_END_WORDS);
	pvr_vdm_entry(w, (uint32_t)(m->va[PVR_USER_LISTS] - PVR_HEAP_LISTS_BASE), pairs);
	pvr_triangle_put(m, PVR_USER_GENERAL, PVR_TRIANGLE_TABLE, w, PVR_VDM_ENTRY_WORDS);
	pvr_vdm_count(w, 1);
	pvr_triangle_put(m, PVR_USER_GENERAL, PVR_TRIANGLE_COUNT, w, PVR_VDM_COUNT_WORDS);
	pvr_vdm_root(w, general + PVR_TRIANGLE_TABLE, general + PVR_TRIANGLE_COUNT);
	pvr_triangle_put(m, PVR_USER_GENERAL, PVR_TRIANGLE_ROOT, w, PVR_VDM_ROOT_WORDS);
}

static inline void
pvr_triangle_list(const struct pvr_triangle_memory *m, uint32_t programs, const struct pvr_triangle_target *t, uint32_t state_words)
{
	const struct pvr_rectangle all = { .x1 = (uint16_t)t->width, .y1 = (uint16_t)t->height };
	const struct pvr_small registers = { .code = programs + PVR_TRIANGLE_LOAD, .data = programs + pvr_triangle_load(PVR_TRIANGLE_OF_CORNERS),
		.data_words = pvr_shared_data_words(1) };
	const uint64_t general = m->va[PVR_USER_GENERAL];
	uint32_t w[PVR_VDM_DRAW_WORDS + 2], *p = w, piece[PVR_VERTEX_PIECE_WORDS];
	const struct pvr_piece start = pvr_vertex_piece(piece, 0, 0, false);
	const struct pvr_small vertex = { .code = programs + PVR_TRIANGLE_VERTEX + 4 * pvr_piece_code(&start),
		.data = programs + PVR_TRIANGLE_VERTEX, .data_words = start.data_words };

	p = pvr_vdm_shared(p, &registers, PVR_TRIANGLE_SHARED);
	p = pvr_vdm_rectangles(p, &all, &all);
	p = pvr_vdm_samples(p, 1);
	p = pvr_vdm_state(p, general + PVR_TRIANGLE_STATE, state_words);
	p = pvr_vdm_vertices(p, &vertex, PVR_VDM_OUTPUTS_FEWEST, pvr_vertex_inputs(false));
	p = pvr_vdm_primitive(p, PVR_TRIANGLES, false, 0);
	p = pvr_vdm_draw(p, PVR_TRIANGLES, PVR_LINK_PLAIN, general + PVR_TRIANGLE_LINK, general + PVR_TRIANGLE_NUMBERS);
	p = pvr_vdm_end(p, general + PVR_TRIANGLE_END);
	pvr_triangle_put(m, PVR_USER_LISTS, 0, w, (uint32_t)(p - w));
	pvr_triangle_root(m, t, (uint32_t)(p - w) / 2);
}

static inline bool
pvr_triangle_valid(const struct pvr_triangle_target *t)
{
	return (t->va & 255) == 0 && t->width >= 32 && t->height >= 32 && t->width <= PVR_PASS_SIDE_MOST && t->height <= PVR_PASS_SIDE_MOST &&
	    t->stride >= t->width && (t->stride & 1) == 0;
}

/* everything written, and the job that draws it: for pvr_client_submit(). false: no such target, and nothing written */
static inline bool
pvr_triangle_job(const struct pvr_triangle_memory *m, const struct pvr_triangle_target *t, struct pvr_user_job *job)
{
	const struct pvr_store store = { .va = t->va, .pack = PVR_PACK_8_8_8_8, .normalised = true, .swizzle = { 2, 1, 0, 3 }, .stride = t->stride };
	const uint32_t shaders = (uint32_t)(m->va[PVR_USER_SHADERS] - PVR_HEAP_USC_BASE);
	const uint32_t programs = (uint32_t)(m->va[PVR_USER_PROGRAMS] - PVR_HEAP_PDS_BASE);
	struct pvr_user_pass *pass = &job->pass;

	if (!pvr_triangle_valid(t)) {
		return false;
	}
	pvr_triangle_shaders(m, &store);
	pvr_triangle_programs(m, shaders);
	pvr_triangle_list(m, programs, t, pvr_triangle_state(m, programs, t));

	__builtin_memset(job, 0, sizeof(*job));
	job->queue = PVR_USER_PICTURES;
	job->size = sizeof(*job);
	pass->width = t->width;
	pass->height = t->height;
	pass->pixel_words = 1;
	pass->root = m->va[PVR_USER_GENERAL] + PVR_TRIANGLE_ROOT;
	pass->vertex_shared = PVR_TRIANGLE_SHARED;
	pass->flags = PVR_USER_EVERYWHERE;
	pass->end.program = programs + PVR_TRIANGLE_STORE;
	pass->end.images = 1;
	pvr_target_image(pass->end.image[0], &store, t->width, t->height);
	pass->background = (struct pvr_user_background){ .launch = programs + PVR_TRIANGLE_START, .shared_code = programs + PVR_TRIANGLE_LOAD,
		.shared_data = programs + pvr_triangle_load(PVR_TRIANGLE_OF_BLUE), .shared_data_words = pvr_shared_data_words(1),
		.shared_registers = PVR_TRIANGLE_SHARED };
	/* one triangle never fills the core's lists: this is only there to be complete, and would lose what was drawn */
	pass->spill = pass->end;
	pass->again = pass->background;
	return true;
}

/* -- what came of it -- */

#define PVR_TRIANGLE_ORANGE     0xffff8040u
#define PVR_TRIANGLE_BLUE       0xff002080u

struct pvr_triangle_seen {
	uint32_t orange, blue, other;   /* pixels */
	uint32_t x, y, found;           /* the first that is not what it has to be */
};

/* every byte the same, or one off: the core may round a half either way */
static inline bool
pvr_triangle_is(uint32_t pixel, uint32_t colour)
{
	for (uint32_t i = 0; i < 32; i += 8) {
		const uint32_t a = pixel >> i & 0xff, b = colour >> i & 0xff;
		if (a > b + 1 || b > a + 1) {
			return false;
		}
	}
	return true;
}

/*
 * Every pixel looked at: orange inside the triangle, blue outside, either on its edge, and that is a pixel wide. read:
 * the pixel at a place counted along rows of `stride`. NULL when all of it is right
 */
static inline const char *
pvr_triangle_look(const struct pvr_triangle_target *t, uint32_t (*read)(void *ctx, uint32_t at), void *ctx, struct pvr_triangle_seen *seen)
{
	bool right = true;

	*seen = (struct pvr_triangle_seen){ 0 };
	for (uint32_t y = 0; y < t->height; y++) {
		/* in sixteenths of a pixel: from 1 / 8 of the height to 7 / 8 the sides go out to 3 / 8 of the width */
		const int64_t down = 8ll * (2 * y + 1) - 2ll * t->height, tall = 12ll * t->height;
		for (uint32_t x = 0; x < t->width; x++) {
			const uint32_t pixel = read(ctx, y * t->stride + x);
			const bool orange = pvr_triangle_is(pixel, PVR_TRIANGLE_ORANGE), blue = pvr_triangle_is(pixel, PVR_TRIANGLE_BLUE);
			const int64_t across = 2ll * x + 1 - t->width, out = (across < 0 ? -across : across) * 4 * tall;
			const int64_t side = down * 3 * t->width, pixel_wide = 8 * tall;
			const bool in = down > 16 && down < tall - 16 && out < side - pixel_wide;
			const bool outside = down < -16 || down > tall + 16 || out > side + pixel_wide;

			seen->orange += orange;
			seen->blue += blue;
			seen->other += !orange && !blue;
			if (right && ((!orange && !blue) || (in && !orange) || (outside && !blue))) {
				right = false;
				seen->x = x;
				seen->y = y;
				seen->found = pixel;
			}
		}
	}
	if (right) {
		return NULL;
	}
	return seen->orange == 0 && seen->blue == 0 ? "nothing of it is in memory" :
	    seen->other != 0 ? "there are pixels that are neither of its colours" :
	    seen->orange == 0 ? "there is the ground, and no triangle" : "the triangle is not where it belongs";
}

#endif /* _HAKIOS_PVR_TRIANGLE_JOB_H_ */
