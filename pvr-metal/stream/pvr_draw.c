/* SPDX-License-Identifier: MIT-0 */
#include "pvr_draw.h"

#include "hakios.pvr_pass.h"

#include <string.h>

/* pairs one draw takes at most, and what every piece keeps for the end */
#define PVR_DRAW_PAIRS          ((PVR_VDM_DRAW_WORDS + 6) / 2)
#define PVR_END_PAIRS           1u
#define PVR_WORDS_ALIGN         16u

/* -- the memory of a list -- */

void
pvr_list_begin(struct pvr_list *list, struct pvr_rooms *rooms, uint32_t width, uint32_t height, uint8_t samples_log2)
{
	/* the registers' words are left as they are: ->draws says that there are none */
	list->rooms = rooms;
	list->width = width;
	list->height = height;
	list->samples_log2 = samples_log2;
	list->at = list->piece = NULL;
	list->pieces = 0;
	list->vertex_shared = 0;
	list->vertex_scratch = list->fragment_scratch = 0;
	list->fragment_atomics = false;
	memset(list->link, 0, sizeof(list->link));
	list->draws = 0;
	list->pipeline = NULL;
	list->shape = PVR_SHAPE_TRIANGLE;
	list->vertex.n = list->fragment.n = 0;
	list->vertex.data = list->fragment.data = 0;
}

static uint32_t
pvr_list_pairs(const struct pvr_list *list)
{
	return (uint32_t)(list->at - list->piece) / 2;
}

/* whether the next draw needs another piece */
static bool
pvr_list_over(const struct pvr_list *list)
{
	return list->piece == NULL || pvr_list_pairs(list) + PVR_DRAW_PAIRS + PVR_END_PAIRS > PVR_VDM_PIECE_PAIRS;
}

static void
pvr_list_piece(struct pvr_list *list)
{
	uint64_t gpu;

	if (list->piece != NULL) {
		list->table[PVR_VDM_ENTRY_WORDS * (list->pieces - 1) + 1] = pvr_list_pairs(list);
	}
	list->at = list->piece = pvr_room_take(list->rooms, PVR_ROOM_LISTS, PVR_VDM_PIECE_BYTES, PVR_VDM_PIECE_BYTES, &gpu);
	pvr_vdm_entry(&list->table[PVR_VDM_ENTRY_WORDS * list->pieces], pvr_room_offset(PVR_ROOM_LISTS, gpu), 0);
	list->pieces++;
}

/* the pairs that name `numbers`, which `link` tells what they are */
static void
pvr_list_name(struct pvr_list *list, enum pvr_primitive primitive, enum pvr_link link, uint64_t numbers)
{
	uint32_t w[PVR_VDM_LINK_WORDS];

	if (list->link[link] == 0) {
		pvr_vdm_link(w, link);
		list->link[link] = pvr_room_put(list->rooms, PVR_ROOM_GENERAL, w, PVR_VDM_LINK_WORDS, PVR_WORDS_ALIGN);
	}
	list->at = pvr_vdm_draw(list->at, primitive, link, list->link[link], numbers);
}

/* -- what a draw says -- */

static uint16_t
pvr_draw_inside(double at, uint32_t side)
{
	return at <= 0 ? 0 : at >= side ? (uint16_t)side : (uint16_t)at;
}

/* the pixels a viewport touches. `!(a > b)` also catches what is not a number */
static struct pvr_rectangle
pvr_draw_viewport(const struct pvr_list *list, const struct pvr_viewport *v)
{
	const double x0 = v->width < 0 ? (double)v->x + v->width : v->x, x1 = v->width < 0 ? v->x : (double)v->x + v->width;
	const double y0 = v->height < 0 ? (double)v->y + v->height : v->y, y1 = v->height < 0 ? v->y : (double)v->y + v->height;

	if (!(x1 > x0) || !(y1 > y0)) {
		return (struct pvr_rectangle){ 0 };
	}
	return (struct pvr_rectangle){ .x0 = pvr_draw_inside(x0, list->width), .y0 = pvr_draw_inside(y0, list->height),
		.x1 = pvr_draw_inside(x1 + 0.999, list->width), .y1 = pvr_draw_inside(y1 + 0.999, list->height) };
}

static struct pvr_rectangle
pvr_draw_scissor(const struct pvr_list *list, const struct pvr_rectangle *s)
{
	struct pvr_rectangle r = *s;

	r.x1 = r.x1 > list->width ? (uint16_t)list->width : r.x1;
	r.y1 = r.y1 > list->height ? (uint16_t)list->height : r.y1;
	return r.x0 >= r.x1 || r.y0 >= r.y1 ? (struct pvr_rectangle){ 0 } : r;
}

static enum pvr_shape
pvr_draw_shape(enum pvr_primitive primitive)
{
	return primitive == PVR_POINTS ? PVR_SHAPE_POINT :
	    primitive == PVR_LINES || primitive == PVR_LINE_STRIP ? PVR_SHAPE_LINE : PVR_SHAPE_TRIANGLE;
}

/* what the core may leave out before it runs a fragment's shader. keeps: a fragment that is seen changes depth or stencil, which
 * one that gives itself up must not */
static enum pvr_seen
pvr_draw_seen(const struct pvr_fragment_program *f, bool keeps)
{
	if (f->gives_depth || (f->stores && !f->early)) {
		return PVR_SEEN_LATE;
	}
	if (f->kills || f->gives_samples) {
		return keeps ? PVR_SEEN_HOLES : PVR_SEEN_THROUGH;
	}
	return f->through || f->reads_pixel || f->stores ? PVR_SEEN_THROUGH : PVR_SEEN_OPAQUE;
}

static bool
pvr_draw_reads(const struct pvr_fragment_program *f, enum pvr_input_kind kind)
{
	for (unsigned i = 0; i < f->n_inputs; i++) {
		if (f->input[i].kind == kind) {
			return true;
		}
	}
	return false;
}

static uint32_t
pvr_draw_state(uint32_t w[PVR_PPP_WORDS_MOST], const struct pvr_list *list, const struct pvr_encoder *e, enum pvr_shape shape)
{
	const struct pvr_pipeline *pipeline = e->pipeline;
	const struct pvr_vertex_program *v = &pipeline->vertex->program->vertex;
	const struct pvr_fragment_program *f = &pipeline->fragment->program->fragment;
	const struct pvr_rectangle scissor = pvr_draw_scissor(list, &e->scissor);
	const bool none = pipeline->nothing || scissor.x1 == 0;
	const struct pvr_ppp state = {
		.shape = shape, .seen = pvr_draw_seen(f, e->keeps_depth || e->stencil), .depth = e->depth, .keeps_depth = e->keeps_depth,
		.bias = e->bias, .stencil = e->stencil, .front = e->front, .back = e->back, .width = 16, .cull = e->cull,
		.front_is_ccw = e->front_is_ccw, .clamps_depth = e->clamps_depth, .numbered = pvr_draw_reads(f, PVR_INPUT_PRIMITIVE),
		.reads_depth = pvr_draw_reads(f, PVR_INPUT_DEPTH), .stores_early = f->stores && f->early, .viewport = e->viewport,
		.tile_x0 = none ? 1 : scissor.x0 / PVR_VDM_TILE, .tile_y0 = none ? 0 : scissor.y0 / PVR_VDM_TILE,
		.tile_x1 = none ? 0 : (scissor.x1 - 1) / PVR_VDM_TILE, .tile_y1 = none ? 0 : (scissor.y1 - 1) / PVR_VDM_TILE,
		.record = pipeline->record, .shared_data = list->fragment.data,
		.smooth = v->smooth, .linear = v->linear, .flat = v->flat, .sized = v->gives_size, .clips = v->clips,
	};

	return pvr_ppp_block(w, &state);
}

/* -- a draw -- */

/* whether the registers are others than the last draw's; then they are the ones kept */
static bool
pvr_draw_registers(struct pvr_kept *next, const struct pvr_kept *last, const struct pvr_shader *shader, const struct pvr_bindings *b)
{
	next->n = shader->program->shared_words;
	pvr_shared_words(next->word, shader->program, shader->tables, b, NULL);
	return next->n != last->n || memcmp(next->word, last->word, next->n * sizeof(next->word[0])) != 0;
}

static uint32_t
pvr_draw_most(uint32_t a, uint32_t b)
{
	return a > b ? a : b;
}

static void
pvr_draw_keep(struct pvr_kept *last, const struct pvr_kept *next)
{
	last->n = next->n;
	memcpy(last->word, next->word, next->n * sizeof(next->word[0]));
}

static bool
pvr_draw_empty(const struct pvr_draw *d)
{
	return (d->arguments == 0 && (d->numbers.count == 0 || d->numbers.instances == 0)) || (d->indexed && d->indices.bytes == 0);
}

static enum pvr_result
pvr_draw_look(const struct pvr_list *list, const struct pvr_encoder *e, const struct pvr_draw *d, struct pvr_say *say)
{
	if (e->pipeline == NULL) {
		return pvr_no(say, "a draw without a pipeline");
	}
	if (e->pipeline->samples_log2 != list->samples_log2) {
		return pvr_no(say, "a pipeline for another number of samples than the picture has");
	}
	if (e->clamps_depth && !e->pipeline->fragment->program->fragment.gives_depth) {
		return pvr_no(say, "depth to be clamped by a fragment shader that was not compiled to");
	}
	if ((e->pipeline->vertex->scratch != 0 && e->vertex.scratch == 0) ||
	    (e->pipeline->fragment->scratch != 0 && e->fragment.scratch == 0)) {
		return pvr_no(say, "a shader that needs scratch and was given none");
	}
	if ((uint32_t)d->primitive >= PVR_PRIMITIVES) {
		return pvr_no(say, "primitives there are not");
	}
	if ((d->arguments & 3) != 0 || (d->indexed && (d->indices.va & (d->indices.wide ? 3 : 1)) != 0)) {
		return pvr_no(say, "indices or arguments that are not aligned");
	}
	return PVR_OK;
}

/* the draw's own words, and the pairs that name them */
static void
pvr_draw_numbers(struct pvr_list *list, const struct pvr_draw *d, bool numbered)
{
	const uint32_t restart = !d->indexed || (d->primitive != PVR_LINE_STRIP && d->primitive != PVR_TRIANGLE_STRIP) ? 0 :
	    d->indices.wide ? 0xffffffffu : 0xffffu;
	struct pvr_rooms *rooms = list->rooms;
	uint32_t w[PVR_VDM_INDEXED_WORDS];
	uint64_t at = d->arguments;

	list->at = pvr_vdm_primitive(list->at, d->primitive, numbered, restart);
	if (d->indexed && d->arguments != 0) {
		pvr_vdm_indices(w, &d->indices);
		at = pvr_room_put(rooms, PVR_ROOM_GENERAL, w, PVR_VDM_INDICES_WORDS, PVR_WORDS_ALIGN);
		pvr_list_name(list, d->primitive, PVR_LINK_INDICES, at);
		list->at = pvr_vdm_primitive(list->at, d->primitive, numbered, restart);
		pvr_list_name(list, d->primitive, PVR_LINK_ARGUMENTS, d->arguments);
	} else if (d->indexed) {
		pvr_vdm_indexed(w, &d->indices, &d->numbers, d->base);
		at = pvr_room_put(rooms, PVR_ROOM_GENERAL, w, PVR_VDM_INDEXED_WORDS, PVR_WORDS_ALIGN);
		pvr_list_name(list, d->primitive, PVR_LINK_INDEXED, at);
	} else {
		if (at == 0) {
			pvr_vdm_numbers(w, &d->numbers);
			at = pvr_room_put(rooms, PVR_ROOM_GENERAL, w, PVR_VDM_NUMBERS_WORDS, PVR_WORDS_ALIGN);
		}
		pvr_list_name(list, d->primitive, PVR_LINK_PLAIN, at);
	}
}

static void
pvr_draw_place(struct pvr_list *list, const struct pvr_encoder *e)
{
	const struct pvr_rectangle scissor = pvr_draw_scissor(list, &e->scissor), viewport = pvr_draw_viewport(list, &e->viewport);
	uint32_t bias[3];

	list->at = pvr_vdm_rectangles(list->at, &scissor, &viewport);
	if (e->bias) {
		memcpy(&bias[0], &e->bias_constant, 4);
		memcpy(&bias[1], &e->bias_slope, 4);
		memcpy(&bias[2], &e->bias_clamp, 4);
		list->at = pvr_vdm_bias(list->at, bias[0], bias[1], bias[2]);
	}
	list->at = pvr_vdm_samples(list->at, (1u << (1u << list->samples_log2)) - 1);
}

/* everything one draw can want: when there is room for that, nothing below can fail */
static void
pvr_draw_need(struct pvr_need *need, const struct pvr_list *list, const struct pvr_pipeline *pipeline)
{
	pvr_shared_need(need, pipeline->vertex);
	pvr_shared_need(need, pipeline->fragment);
	pvr_need(need, PVR_ROOM_GENERAL, PVR_PPP_WORDS_MOST * 4, PVR_WORDS_ALIGN);
	pvr_need(need, PVR_ROOM_GENERAL, PVR_VDM_INDEXED_WORDS * 4, PVR_WORDS_ALIGN);
	for (uint32_t i = 0; i < 2; i++) {
		pvr_need(need, PVR_ROOM_GENERAL, PVR_VDM_LINK_WORDS * 4, PVR_WORDS_ALIGN);
	}
	if (pvr_list_over(list)) {
		pvr_need(need, PVR_ROOM_LISTS, PVR_VDM_PIECE_BYTES, PVR_VDM_PIECE_BYTES);
	}
}

enum pvr_result
pvr_list_draw(struct pvr_list *list, struct pvr_encoder *e, const struct pvr_draw *d, struct pvr_say *say)
{
	const struct pvr_pipeline *pipeline = e->pipeline;
	const enum pvr_shape shape = pvr_draw_shape(d->primitive);
	const bool first = list->draws == 0, other = first || pipeline != list->pipeline;
	struct pvr_need need = { 0 };
	bool vertex = false, fragment = false;
	struct pvr_kept next;
	struct pvr_small small;
	enum pvr_result result;

	if ((result = pvr_draw_look(list, e, d, say)) != PVR_OK) {
		return result;
	}
	if (pvr_draw_empty(d)) {
		return PVR_OK;
	}
	pvr_draw_need(&need, list, pipeline);
	if ((result = pvr_rooms_have(list->rooms, &need, say)) != PVR_OK) {
		return result;
	}
	if (pvr_list_over(list)) {
		if (list->pieces == PVR_PIECES_MOST) {
			return pvr_no(say, "more draws than one pass can have");
		}
		pvr_list_piece(list);
	}

	if (other || (e->changed & PVR_CHANGED_VERTEX) != 0) {
		vertex = pvr_draw_registers(&next, &list->vertex, pipeline->vertex, &e->vertex);
		if ((vertex || first) && next.n != 0) {
			list->vertex.data = pvr_shared_put(list->rooms, pipeline->vertex, next.word);
			small = (struct pvr_small){ .code = pipeline->vertex->shared_code, .data = list->vertex.data,
				.data_words = pvr_shared_data_words(pipeline->vertex->shared_loads) };
			list->at = pvr_vdm_shared(list->at, &small, next.n);
			list->vertex_shared = pvr_draw_most(list->vertex_shared, next.n);
		}
		pvr_draw_keep(&list->vertex, &next);
	}
	if (other || (e->changed & PVR_CHANGED_FRAGMENT) != 0) {
		fragment = pvr_draw_registers(&next, &list->fragment, pipeline->fragment, &e->fragment);
		if (fragment || first) {
			list->fragment.data = next.n != 0 ? pvr_shared_put(list->rooms, pipeline->fragment, next.word) : 0;
		}
		pvr_draw_keep(&list->fragment, &next);
	}
	if (first || (e->changed & (PVR_CHANGED_PLACE | PVR_CHANGED_BIAS)) != 0) {
		pvr_draw_place(list, e);
	}
	if (other || fragment || shape != list->shape || (e->changed & (PVR_CHANGED_PLACE | PVR_CHANGED_BIAS | PVR_CHANGED_STATE)) != 0) {
		uint32_t w[PVR_PPP_WORDS_MOST];
		const uint32_t n = pvr_draw_state(w, list, e, shape);

		list->at = pvr_vdm_state(list->at, pvr_room_put(list->rooms, PVR_ROOM_GENERAL, w, n, PVR_WORDS_ALIGN), n);
	}
	small = (struct pvr_small){ .code = pipeline->vertex_code, .data = pipeline->vertex_data, .data_words = pipeline->vertex_data_words };
	list->at = pvr_vdm_vertices(list->at, &small, pipeline->vertex->program->vertex.words, pvr_vertex_inputs(pipeline->vertex->program->vertex.bases));
	pvr_draw_numbers(list, d, pvr_draw_reads(&pipeline->fragment->program->fragment, PVR_INPUT_PRIMITIVE));

	list->vertex_scratch = pvr_draw_most(list->vertex_scratch, pipeline->vertex->scratch);
	list->fragment_scratch = pvr_draw_most(list->fragment_scratch, pipeline->fragment->scratch);
	list->fragment_atomics |= pipeline->fragment->program->atomics;
	list->pipeline = pipeline;
	list->shape = shape;
	list->draws++;
	e->changed = 0;
	return PVR_OK;
}

/* a picture nothing is drawn in has a list with only the end */
enum pvr_result
pvr_list_end(struct pvr_list *list, uint64_t *root, struct pvr_say *say)
{
	uint32_t w[PVR_VDM_ROOT_WORDS], end[PVR_PPP_END_WORDS];
	struct pvr_need need = { 0 };
	enum pvr_result result;
	uint64_t table, count;

	pvr_need(&need, PVR_ROOM_GENERAL, PVR_VDM_ENTRY_WORDS * 4 * (list->pieces + 1), PVR_WORDS_ALIGN);
	pvr_need(&need, PVR_ROOM_GENERAL, sizeof(end), PVR_WORDS_ALIGN);
	pvr_need(&need, PVR_ROOM_GENERAL, PVR_VDM_COUNT_WORDS * 4, PVR_WORDS_ALIGN);
	pvr_need(&need, PVR_ROOM_GENERAL, sizeof(w), PVR_WORDS_ALIGN);
	if (list->piece == NULL) {
		pvr_need(&need, PVR_ROOM_LISTS, PVR_VDM_PIECE_BYTES, PVR_VDM_PIECE_BYTES);
	}
	if ((result = pvr_rooms_have(list->rooms, &need, say)) != PVR_OK) {
		return result;
	}
	if (list->piece == NULL) {
		pvr_list_piece(list);
	}
	pvr_ppp_end(end, (list->width + PVR_VDM_TILE - 1) / PVR_VDM_TILE, (list->height + PVR_VDM_TILE - 1) / PVR_VDM_TILE);
	list->at = pvr_vdm_end(list->at, pvr_room_put(list->rooms, PVR_ROOM_GENERAL, end, PVR_PPP_END_WORDS, PVR_WORDS_ALIGN));
	list->table[PVR_VDM_ENTRY_WORDS * (list->pieces - 1) + 1] = pvr_list_pairs(list);

	table = pvr_room_put(list->rooms, PVR_ROOM_GENERAL, list->table, PVR_VDM_ENTRY_WORDS * list->pieces, PVR_WORDS_ALIGN);
	pvr_vdm_count(w, list->pieces);
	count = pvr_room_put(list->rooms, PVR_ROOM_GENERAL, w, PVR_VDM_COUNT_WORDS, PVR_WORDS_ALIGN);
	pvr_vdm_root(w, table, count);
	*root = pvr_room_put(list->rooms, PVR_ROOM_GENERAL, w, PVR_VDM_ROOT_WORDS, PVR_WORDS_ALIGN);
	return PVR_OK;
}
