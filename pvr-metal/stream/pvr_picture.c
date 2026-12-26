/* SPDX-License-Identifier: MIT-0 */
#include "pvr_picture.h"

#include "hakios.pvr_launch.h"

#include <string.h>

#define PVR_TILE_END_ALIGN      64u

uint32_t
pvr_picture_words(const struct pvr_picture_state *state, uint8_t at[PVR_STORES_MOST])
{
	struct pvr_store store;
	uint32_t words = 0;

	for (uint32_t i = 0; i < PVR_STORES_MOST; i++) {
		at[i] = (uint8_t)words;
		words += pvr_pixel_store(state->target[i].pixel, &store);
	}
	return words;
}

static enum pvr_result
pvr_picture_place(const struct pvr_target_place *place, uint32_t width, uint32_t height, struct pvr_say *say)
{
	if (place->address == 0) {
		return pvr_no(say, "a target without memory");
	}
	if ((place->address & (place->stride != 0 ? PVR_ROWS_ALIGN - 1 : 3)) != 0 || (place->stride & 1) != 0) {
		return pvr_no(say, "a target that is not aligned");
	}
	if ((place->width != 0 && place->width < width) || (place->height != 0 && place->height < height)) {
		return pvr_no(say, "a target smaller than the picture");
	}
	return PVR_OK;
}

static enum pvr_result
pvr_picture_look(const struct pvr_picture_state *s, struct pvr_say *say)
{
	uint8_t at[PVR_STORES_MOST];
	uint32_t stores = 0;
	struct pvr_store store;
	enum pvr_result result;

	if (s->width == 0 || s->height == 0 || s->width > PVR_PASS_SIDE_MOST || s->height > PVR_PASS_SIDE_MOST || s->samples_log2 > 3) {
		return pvr_no(say, "a picture of a size there is not");
	}
	if (pvr_picture_words(s, at) > PVR_PASS_PIXEL_WORDS) {
		return pvr_no(say, "targets that take more of a pixel than there is");
	}
	for (uint32_t i = 0; i < PVR_STORES_MOST; i++) {
		const struct pvr_picture_target *t = &s->target[i];

		if (t->pixel == PVR_PIXEL_NONE) {
			continue;
		}
		if (pvr_pixel_store(t->pixel, &store) == 0) {
			return pvr_no(say, "a target of a format that is not drawn to");
		}
		if ((result = pvr_picture_place(&t->image, s->width, s->height, say)) != PVR_OK ||
		    (t->resolved.address != 0 && (result = pvr_picture_place(&t->resolved, s->width, s->height, say)) != PVR_OK)) {
			return result;
		}
		if (t->resolved.address != 0 && s->samples_log2 == 0) {
			return pvr_no(say, "one sample made of one");
		}
		stores += (uint32_t)t->stores + (t->resolved.address != 0);
	}
	if (stores > PVR_STORES_MOST) {
		return pvr_no(say, "more images stored than one pass can");
	}
	if ((s->start.shader != NULL && s->start.shader->scratch != 0) || (s->again.shader != NULL && s->again.shader->scratch != 0)) {
		return pvr_no(say, "a shader for the start of a tile that needs scratch");
	}
	if ((s->depth_width != 0 && s->depth_width < s->width) || (s->depth_height != 0 && s->depth_height < s->height)) {
		return pvr_no(say, "a depth or stencil smaller than the picture");
	}
	if ((s->depth.here && s->depth_address == 0) || (s->stencil.here && s->stencil_address == 0)) {
		return pvr_no(say, "a depth or stencil without memory");
	}
	return PVR_OK;
}

/* -- the end of a tile -- */

static void
pvr_picture_put_place(struct pvr_store *store, const struct pvr_target_place *place)
{
	store->va = place->address;
	store->stride = place->stride;
	store->width = place->width;
	store->height = place->height;
}

/* all: every target as it is, to go on with later */
static uint32_t
pvr_picture_stores(struct pvr_store store[PVR_STORES_MOST], const struct pvr_picture_state *s, bool all)
{
	uint8_t at[PVR_STORES_MOST];
	uint32_t n = 0;

	pvr_picture_words(s, at);
	for (uint32_t i = 0; i < PVR_STORES_MOST; i++) {
		const struct pvr_picture_target *t = &s->target[i];
		struct pvr_store one = { .word = at[i] };

		if (t->pixel == PVR_PIXEL_NONE) {
			continue;
		}
		pvr_pixel_store(t->pixel, &one);
		if (all || t->stores) {
			pvr_picture_put_place(&one, &t->image);
			store[n++] = one;
		}
		if (!all && t->resolved.address != 0) {
			pvr_picture_put_place(&one, &t->resolved);
			one.averages = true;
			store[n++] = one;
		}
	}
	return n;
}

static void
pvr_picture_ends(struct pvr_stores *stores, const struct pvr_picture_state *s, bool all, struct pvr_rooms *rooms)
{
	struct pvr_store store[PVR_STORES_MOST] = { 0 };
	const uint32_t n = pvr_picture_stores(store, s, all);
	uint32_t w[PVR_TILE_END_WORDS], launch[PVR_FRAGMENT_PIECE_WORDS];
	struct pvr_piece piece;
	uint64_t gpu;

	gpu = pvr_room_put(rooms, PVR_ROOM_SHADERS, w, pvr_tile_end(w, store, n), PVR_TILE_END_ALIGN);
	piece = pvr_fragment_piece(launch, pvr_room_offset(PVR_ROOM_SHADERS, gpu), 0, false);
	stores->program = pvr_room_offset(PVR_ROOM_PROGRAMS, pvr_room_put(rooms, PVR_ROOM_PROGRAMS, launch, piece.words, PVR_PDS_ALIGN));
	stores->images = n;
	for (uint32_t i = 0; i < n; i++) {
		pvr_target_image(stores->image[i], &store[i], s->width, s->height);
	}
}

/* -- the start of one -- */

static void
pvr_picture_start_need(struct pvr_need *need, const struct pvr_picture_start *start)
{
	if (start->shader != NULL) {
		pvr_shared_need(need, start->shader);
		pvr_need(need, PVR_ROOM_PROGRAMS, PVR_FRAGMENT_PIECE_WORDS * 4, PVR_PDS_ALIGN);
	}
}

static void
pvr_picture_start_put(struct pvr_background *b, const struct pvr_picture_start *start, uint32_t pixel_words, bool many,
    struct pvr_rooms *rooms)
{
	uint32_t word[PVR_SHAREDS_MOST], w[PVR_FRAGMENT_PIECE_WORDS];
	const struct pvr_shader *shader = start->shader;
	struct pvr_piece piece;

	*b = (struct pvr_background){ 0 };
	if (shader == NULL) {
		return;
	}
	piece = pvr_background_piece(w, shader->code, shader->program->temps, many, (1u << pixel_words) - 1);
	b->launch = pvr_room_offset(PVR_ROOM_PROGRAMS, pvr_room_put(rooms, PVR_ROOM_PROGRAMS, w, piece.words, PVR_PDS_ALIGN));
	if (shader->shared_loads != 0) {
		pvr_shared_words(word, shader->program, shader->tables, start->bindings, NULL);
		b->shared_code = shader->shared_code;
		b->shared_data = pvr_shared_put(rooms, shader, word);
		b->shared_data_words = pvr_shared_data_words(shader->shared_loads);
		b->shared_registers = shader->program->shared_words;
	}
}

/* -- the pass -- */

static uint32_t
pvr_picture_depth_bits(enum pvr_depth_kind kind, float clear)
{
	const float most = kind == PVR_DEPTH_16 ? 65535.0f : 16777215.0f;
	uint32_t bits;

	if (kind == PVR_DEPTH_16 || kind == PVR_DEPTH_24_STENCIL_8) {
		return !(clear > 0) ? 0 : clear >= 1 ? (uint32_t)most : (uint32_t)((double)clear * most + 0.5);
	}
	memcpy(&bits, &clear, sizeof(bits));
	return bits;
}

static struct pvr_plane
pvr_picture_plane(const struct pvr_picture_plane *p)
{
	return (struct pvr_plane){ .here = p->here, .loads = p->here && p->starts == PVR_START_IMAGE, .stores = p->here && p->stores };
}

enum pvr_result
pvr_picture_begin(struct pvr_picture *picture, const struct pvr_picture_state *s, struct pvr_rooms *rooms, struct pvr_say *say)
{
	const bool many = s->samples_log2 != 0;
	struct pvr_need need = { 0 };
	struct pvr_pass *pass = &picture->pass;
	uint8_t at[PVR_STORES_MOST];
	enum pvr_result result;
	bool stored = false;

	if ((result = pvr_picture_look(s, say)) != PVR_OK) {
		return result;
	}
	for (uint32_t i = 0; i < 2; i++) {
		pvr_need(&need, PVR_ROOM_SHADERS, PVR_TILE_END_WORDS * 4, PVR_TILE_END_ALIGN);
		pvr_need(&need, PVR_ROOM_PROGRAMS, PVR_FRAGMENT_PIECE_WORDS * 4, PVR_PDS_ALIGN);
	}
	pvr_picture_start_need(&need, &s->start);
	pvr_picture_start_need(&need, &s->again);
	if ((result = pvr_rooms_have(rooms, &need, say)) != PVR_OK) {
		return result;
	}
	*pass = (struct pvr_pass){ .width = s->width, .height = s->height, .samples_log2 = s->samples_log2,
		.pixel_words = (uint8_t)pvr_picture_words(s, at) };
	pvr_picture_ends(&pass->end, s, false, rooms);
	pvr_picture_ends(&pass->spill, s, true, rooms);
	pvr_picture_start_put(&pass->background, &s->start, pass->pixel_words, many, rooms);
	pvr_picture_start_put(&pass->again, &s->again, pass->pixel_words, many, rooms);
	pass->depth = (struct pvr_pass_depth){ .kind = s->depth_kind, .depth = pvr_picture_plane(&s->depth),
		.stencil = pvr_picture_plane(&s->stencil), .va = s->depth_address, .stencil_va = s->stencil_address, .bytes = s->depth_bytes,
		.width = s->depth_width, .height = s->depth_height,
		.clear = pvr_picture_depth_bits(s->depth_kind, s->clear_depth), .clear_stencil = s->clear_stencil };

	/* tiles nothing is drawn in: only what was cleared has to get to memory from there, or into the image of one sample */
	for (uint32_t i = 0; i < PVR_STORES_MOST; i++) {
		const struct pvr_picture_target *t = &s->target[i];

		stored |= t->pixel != PVR_PIXEL_NONE && ((t->stores && t->starts == PVR_START_CLEAR) || t->resolved.address != 0);
	}
	pass->everywhere = stored || (pass->depth.depth.stores && s->depth.starts == PVR_START_CLEAR) ||
	    (pass->depth.stencil.stores && s->stencil.starts == PVR_START_CLEAR);
	pvr_list_begin(&picture->list, rooms, s->width, s->height, s->samples_log2);
	return PVR_OK;
}

/* -- the job -- */

static struct pvr_user_background
pvr_picture_user(const struct pvr_background *b)
{
	return (struct pvr_user_background){ .launch = b->launch, .shared_code = b->shared_code, .shared_data = b->shared_data,
		.shared_data_words = b->shared_data_words, .shared_registers = b->shared_registers };
}

static void
pvr_picture_user_stores(struct pvr_user_stores *to, const struct pvr_stores *from)
{
	to->program = from->program;
	to->images = from->images;
	memcpy(to->image, from->image, sizeof(to->image));
}

enum pvr_result
pvr_picture_end(struct pvr_picture *picture, struct pvr_user_job *job, struct pvr_say *say)
{
	struct pvr_pass *p = &picture->pass;
	struct pvr_user_pass *u = &job->pass;
	enum pvr_result result;

	if ((result = pvr_list_end(&picture->list, &p->root, say)) != PVR_OK) {
		return result;
	}
	p->vertex_shared = picture->list.vertex_shared;
	p->vertex_scratch = picture->list.vertex_scratch;
	p->fragment_scratch = picture->list.fragment_scratch;
	memset(job, 0, sizeof(*job));
	job->queue = PVR_USER_PICTURES;
	job->size = sizeof(*job);
	u->width = p->width;
	u->height = p->height;
	u->samples_log2 = p->samples_log2;
	u->pixel_words = p->pixel_words;
	u->root = p->root;
	u->vertex_shared = p->vertex_shared;
	u->vertex_scratch = p->vertex_scratch;
	u->fragment_scratch = p->fragment_scratch;
	u->flags = (p->everywhere ? PVR_USER_EVERYWHERE : 0) | (p->depth.depth.here ? PVR_USER_DEPTH : 0) |
	    (p->depth.depth.loads ? PVR_USER_DEPTH_LOADS : 0) | (p->depth.depth.stores ? PVR_USER_DEPTH_STORES : 0) |
	    (p->depth.stencil.here ? PVR_USER_STENCIL : 0) | (p->depth.stencil.loads ? PVR_USER_STENCIL_LOADS : 0) |
	    (p->depth.stencil.stores ? PVR_USER_STENCIL_STORES : 0) | (picture->list.fragment_atomics ? PVR_USER_PASS_ATOMICS : 0);
	pvr_picture_user_stores(&u->end, &p->end);
	pvr_picture_user_stores(&u->spill, &p->spill);
	u->background = pvr_picture_user(&p->background);
	u->again = pvr_picture_user(&p->again);
	u->depth_kind = p->depth.kind;
	u->depth_clear = p->depth.clear;
	u->stencil_clear = p->depth.clear_stencil;
	u->depth_bytes = p->depth.bytes;
	u->depth_width = p->depth.width;
	u->depth_height = p->depth.height;
	u->depth = p->depth.va;
	u->stencil = p->depth.stencil_va;
	return PVR_OK;
}
