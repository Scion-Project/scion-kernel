/* SPDX-License-Identifier: MIT-0 */
/* Draws: thousands with states changed at random, and each has to have what was set when it was made. */
#include "pvr_stream_test.h"

#include "hakios.pvr_pass.h"

#include <stddef.h>

#define PIPELINES       12u
#define DRAWS           6000u
#define WIDTH           1000u
#define HEIGHT          700u

static struct pvr_rooms rooms;
static struct fake vertices[PIPELINES], fragments[PIPELINES];
static struct pvr_shader vertex[PIPELINES], fragment[PIPELINES];
static struct pvr_pipeline pipeline[PIPELINES];
static struct pvr_list list;

/* what was asked for */
struct asked {
	uint32_t pipe, vertex_seed, fragment_seed;
	struct pvr_encoder e;                   /* its bindings are made again from the seeds */
	struct pvr_draw d;
	uint32_t scissor[4], viewport[4];       /* left, top, right, bottom */
};
static struct asked *asked;

static void
pipelines_make(void)
{
	enum pvr_result result;

	for (uint32_t i = 0; i < PIPELINES; i++) {
		static const uint32_t words[PIPELINES] = { 0, 2, 64, 65, 20, 0, 129, 480, 7, 100, 64, 3 };
		struct pvr_fragment_program *f = &fragments[i].program.fragment;
		struct pvr_vertex_program *v = &vertices[i].program.vertex;

		fake_make(&vertices[i], 10 * i + 3, words[i]);
		fake_make(&fragments[i], 10 * i + 5, words[(i * 5 + 1) % PIPELINES]);
		fake_link(&vertices[i], &fragments[i], i % 3 * 8 + (i == 4), i % 4, i % 5 / 2 * 3);
		v->bases = i % 2 != 0;
		v->clips = i == 6 ? 5 : 0;
		v->gives_size = i == 7;
		v->words += v->gives_size + (v->clips != 0 ? 2 : 0);
		f->kills = i == 1;
		f->reads_pixel = i == 2;
		f->stores = i == 3 || i == 4;
		f->early = i == 4;
		f->gives_depth = i == 5;
		f->through = i == 8;
		vertices[i].program.atomics = i == 6;
		fragments[i].program.atomics = i == 3;
		if (i == 9) {
			f->input[f->n_inputs++] = (struct pvr_input){ .kind = PVR_INPUT_PRIMITIVE, .parts = 1, .at = (uint8_t)f->coefficients++ };
		}
		vertices[i].program.scratch_bytes = i == 6 ? 700 : 0;
		fragments[i].program.scratch_bytes = i == 7 ? 3000 : 0;
		WITH_ROOM(&rooms, result, pvr_shader_place(&vertex[i], &vertices[i].program, &rooms, say));
		CHECK(result == PVR_OK);
		WITH_ROOM(&rooms, result, pvr_shader_place(&fragment[i], &fragments[i].program, &rooms, say));
		CHECK(result == PVR_OK);
		WITH_ROOM(&rooms, result, pvr_pipeline_make(&pipeline[i],
		    &(struct pvr_pipeline_state){ .vertex = &vertex[i], .fragment = &fragment[i], .nothing = i == 10 }, &rooms, say));
		CHECK(result == PVR_OK);
	}
}

/* -- one draw after another -- */

/* a side of a rectangle, sometimes outside the picture on either side */
static void
random_span(float *at, float *size, uint32_t *from, uint32_t *to, uint32_t side)
{
	const int32_t a = (int32_t)random_below(side + 400) - 200, n = (int32_t)random_below(side) + 1;
	const int32_t b = a + n;
	const bool turned = random_below(4) == 0;

	*at = (float)(turned ? b : a);
	*size = (float)(turned ? -n : n);
	*from = a < 0 ? 0 : (uint32_t)a > side ? side : (uint32_t)a;
	*to = b < 0 ? 0 : (uint32_t)b > side ? side : (uint32_t)b;
}

static void
change_place(struct asked *a, struct pvr_encoder *e)
{
	float x, y, w, h;

	random_span(&x, &w, &a->viewport[0], &a->viewport[2], WIDTH);
	random_span(&y, &h, &a->viewport[1], &a->viewport[3], HEIGHT);
	e->viewport = (struct pvr_viewport){ .x = x, .y = y, .width = w, .height = h, .far = 1 };
	e->scissor = (struct pvr_rectangle){ .x0 = (uint16_t)random_below(WIDTH + 50), .y0 = (uint16_t)random_below(HEIGHT + 50) };
	e->scissor.x1 = (uint16_t)(e->scissor.x0 + random_below(500));
	e->scissor.y1 = (uint16_t)(e->scissor.y0 + random_below(500));
	a->scissor[0] = e->scissor.x0;
	a->scissor[1] = e->scissor.y0;
	a->scissor[2] = e->scissor.x1 < WIDTH ? e->scissor.x1 : WIDTH;
	a->scissor[3] = e->scissor.y1 < HEIGHT ? e->scissor.y1 : HEIGHT;
	if (a->scissor[0] >= a->scissor[2] || a->scissor[1] >= a->scissor[3]) {
		memset(a->scissor, 0, sizeof(a->scissor));
	}
	e->changed |= PVR_CHANGED_PLACE;
}

static void
change_state(struct pvr_encoder *e)
{
	e->cull = (enum pvr_cull)random_below(3);
	e->front_is_ccw = random_below(2) != 0;
	e->depth = (enum pvr_compare)random_below(8);
	e->keeps_depth = random_below(2) != 0;
	e->stencil = random_below(3) == 0;
	e->front.reference = (uint8_t)random_below(256);
	e->back.reference = random_below(2) != 0 ? e->front.reference : 9;
	e->changed |= PVR_CHANGED_STATE;
}

static void
change_bias(struct pvr_encoder *e)
{
	e->bias = random_below(3) != 0;
	e->bias_constant = (float)random_below(9);
	e->bias_slope = 0.5f * (float)random_below(9);
	e->bias_clamp = -(float)random_below(9);
	e->changed |= PVR_CHANGED_BIAS;
}

static void
random_draw(struct pvr_draw *d)
{
	const uint32_t arguments[5] = { random_below(1000), random_below(10), random_below(77), random_below(55), random_below(33) };

	*d = (struct pvr_draw){ .primitive = (enum pvr_primitive)random_below(PVR_PRIMITIVES), .indexed = random_below(2) != 0,
		.numbers = { .count = 1 + random_below(5000), .instances = 1 + random_below(5), .first = random_below(100), .first_instance = random_below(9) } };
	if (d->indexed) {
		d->indices = (struct pvr_indices){ .va = 0xb8ab000000ull + 4 * random_below(1000), .bytes = 1 + random_below(1u << 20), .wide = random_below(2) != 0 };
		d->base = (int32_t)random_below(200) - 100;
	}
	if (random_below(4) == 0) {
		d->arguments = memory_put(arguments, 5);
		d->numbers = (struct pvr_numbers){ 0 };
	}
}

static void
draws_make(uint32_t n, struct pvr_encoder *e)
{
	struct pvr_say say_, *say = &say_;
	enum pvr_result result;
	uint32_t made = 0;

	pvr_list_begin(&list, &rooms, WIDTH, HEIGHT, 0);
	while (made < n) {
		struct asked *a = &asked[made];

		/* what is the same as for the last one is said to have changed as well now and then */
		if (made == 0 || random_below(3) == 0) {
			a->pipe = random_below(PIPELINES);
			e->pipeline = &pipeline[a->pipe];
		}
		if (made == 0 || random_below(3) == 0) {
			a->vertex_seed = random_below(4);
			fake_bindings(&e->vertex, a->vertex_seed);
			e->changed |= PVR_CHANGED_VERTEX;
		}
		if (made == 0 || random_below(3) == 0) {
			a->fragment_seed = random_below(4);
			fake_bindings(&e->fragment, a->fragment_seed);
			e->changed |= PVR_CHANGED_FRAGMENT;
		}
		if (made == 0 || random_below(5) == 0) {
			change_place(a, e);
		}
		if (random_below(5) == 0) {
			change_state(e);
		}
		if (random_below(6) == 0) {
			change_bias(e);
		}
		random_draw(&a->d);
		if (random_below(20) == 0) {    /* nothing to draw: not there, and what has changed still has */
			const uint32_t changed = e->changed;
			struct pvr_draw none = a->d;

			none.arguments = 0;
			none.numbers.count = 0;
			CHECK(pvr_list_draw(&list, e, &none, say) == PVR_OK && e->changed == changed);
		}
		WITH_ROOM(&rooms, result, pvr_list_draw(&list, e, &a->d, say));
		CHECK(result == PVR_OK && e->changed == 0);
		memcpy(&a->e, e, offsetof(struct pvr_encoder, vertex));
		if (++made < n) {
			asked[made] = *a;
		}
	}
}

/* -- and what the core gets -- */

static void
look_state(const struct seen *s, const struct asked *a)
{
	const struct pvr_fragment_program *f = &fragments[a->pipe].program.fragment;
	const struct pvr_vertex_program *v = &vertices[a->pipe].program.vertex;
	const struct pvr_encoder *e = &a->e;
	const uint32_t sides = s->state[0] >> 3 & 1, stencil = s->state[0] >> 4 & 1, *tail = &s->state[4 + sides + stencil];
	const uint32_t shape = a->d.primitive == PVR_POINTS ? 4 : a->d.primitive <= PVR_LINE_STRIP ? 1 : 0;
	/* measured for each kind of fragment shader (tools/pvr_graphics_words.h) */
	const uint32_t seen = f->gives_depth || (f->stores && !f->early) ? 5 : f->kills ? (e->keeps_depth || e->stencil ? 2 : 1) :
	    f->reads_pixel || f->through || f->stores ? 1 : 0;
	const bool none = a->pipe == 10 || a->scissor[2] == 0;

	CHECK(stencil == e->stencil && s->state_words == 23u + sides + stencil);
	CHECK((s->state[1] >> 17 & 1) == e->bias);
	CHECK(s->state[2] >> 28 == shape && (s->state[2] >> 25 & 7) == seen && (s->state[2] >> 17 & 7) == (uint32_t)e->depth);
	CHECK((s->state[2] >> 21 & 1) == !e->keeps_depth && (s->state[2] & 0xff) == (e->stencil ? e->front.reference : 0u));
	CHECK(!sides || (s->state[4] & 0xff) == e->back.reference);
	CHECK((tail[1] >> 31) == (v->smooth + v->flat + v->linear != 0));
	if (none) {
		CHECK(tail[2] == 0x83ff0000 && tail[3] == 0x03ff0000);
	} else {
		CHECK(tail[2] == (0x80000000 | a->scissor[0] / 32 << 16 | (a->scissor[2] - 1) / 32));
		CHECK(tail[3] == (a->scissor[1] / 32 << 16 | (a->scissor[3] - 1) / 32));
	}
	CHECK(tail[4] == pvr_ppp_bits(e->viewport.x + e->viewport.width / 2) && tail[7] == pvr_ppp_bits(-e->viewport.height / 2));
	CHECK(tail[11] >> 24 == v->words && (tail[11] & 0xff) == v->clips && (tail[11] >> 18 & 1) == v->gives_size);
	CHECK(tail[12] == ((uint32_t)v->linear << 16 | (uint32_t)v->flat << 8 | v->smooth));
	CHECK((tail[15] >> 16 & 1) == e->front_is_ccw && (tail[15] & 3) == (uint32_t)e->cull && (tail[15] >> 12 & 1) == (a->pipe == 9));
}

static void
look_numbers(const struct seen *s, const struct pvr_draw *d)
{
	static const uint32_t shapes[PVR_PRIMITIVES] = { 0x80, 0x80080, 0x100080, 0x200080, 0x280080 };
	const bool strip = d->indexed && (d->primitive == PVR_LINE_STRIP || d->primitive == PVR_TRIANGLE_STRIP);

	CHECK(s->shape == shapes[d->primitive] && s->indexed == d->indexed);
	/* the index that starts a strip again: all ones, 23 bits on */
	CHECK((s->restart & 0xff800000) == (strip ? 0xff800000 : 0) && s->high == (strip ? d->indices.wide ? 0xffffffu : 0xffu : 0));
	if (d->indexed) {
		CHECK(s->indices == d->indices.va && s->index_bytes == d->indices.bytes && s->wide == d->indices.wide);
	}
	if (d->arguments != 0) {
		CHECK(s->arguments == d->arguments);
		return;
	}
	CHECK(s->numbers[0] == d->numbers.count && s->numbers[1] == d->numbers.instances && s->numbers[2] == d->numbers.first);
	CHECK(s->numbers[3] == (d->indexed ? (uint32_t)d->base : d->numbers.first_instance));
	CHECK(!d->indexed || s->numbers[4] == d->numbers.first_instance);
}

/* a fragment's coefficients: each word is made once, in its own way and out of its place behind the vertex's position. Places are in
 * halves, 1 / w first; the last step says that it is the last */
static void
look_coefficients(uint32_t record, const struct pvr_vertex_program *v, const struct pvr_fragment_program *f)
{
	uint32_t from[128][2] = { 0 }, i = 0;
	const uint32_t *w;

	CHECK(f->n_inputs != 0 || record == 0);
	if (f->n_inputs == 0) {
		return;
	}
	do {
		w = memory_in(PVR_ROOM_PROGRAMS, record + 8 * i++, 2);
		for (uint32_t k = 0; k <= (w[0] >> 18 & 3); k++) {
			const uint32_t to = (w[1] >> 22 & 0x1ff) + k;

			CHECK(to < 128 && from[to][1]++ == 0);
			from[to][0] = (w[0] & 0xffff00ffu & ~(3u << 18)) + 2 * k;
		}
	} while ((w[1] & 1u << 31) == 0);
	for (i = 0; i < f->n_inputs; i++) {
		const struct pvr_input *in = &f->input[i];
		const uint32_t kind = in->kind == PVR_INPUT_SMOOTH ? 0x03010000u : in->kind == PVR_INPUT_LINEAR ? 0x03000000u : 0;
		uint32_t at = 0;

		for (uint32_t k = 0; k < v->n_outputs; k++) {
			at = v->output[k].slot == in->slot ? v->output[k].at : at;
		}
		for (uint32_t k = 0; k < in->parts; k++) {
			CHECK(from[in->at + k][1]-- == 1);
			if (in->kind == PVR_INPUT_SMOOTH || in->kind == PVR_INPUT_LINEAR || in->kind == PVR_INPUT_FLAT) {
				CHECK(from[in->at + k][0] == kind + 2 * (at + k - 3));
			}
		}
	}
	for (i = 0; i < 128; i++) {
		CHECK(from[i][1] == 0);
	}
}

static void
look_draw(const struct seen *s, uint32_t n, void *with)
{
	const struct asked *a = &asked[n];
	const struct pvr_vertex_program *v = &vertices[a->pipe].program.vertex;
	const struct pvr_fragment_program *f = &fragments[a->pipe].program.fragment;
	static struct pvr_bindings b;
	const uint32_t *w;

	CHECK(n < *(const uint32_t *)with);
	look_state(s, a);
	look_numbers(s, &a->d);
	CHECK(s->scissor[0] == (a->scissor[2] << 16 | a->scissor[0]) && s->scissor[1] == (a->scissor[3] << 16 | a->scissor[1]));
	if (a->viewport[2] > a->viewport[0] && a->viewport[3] > a->viewport[1]) {
		CHECK(s->viewport[0] == (a->viewport[2] << 16 | a->viewport[0]) && s->viewport[1] == (a->viewport[3] << 16 | a->viewport[1]));
	}
	CHECK(s->samples == 1);
	if (a->e.bias) {
		CHECK(s->bias[0] == pvr_ppp_bits(a->e.bias_constant) && s->bias[1] == pvr_ppp_bits(a->e.bias_slope) &&
		    s->bias[2] == pvr_ppp_bits(a->e.bias_clamp));
	}
	/* the shaders, and what they are given */
	CHECK(s->vertex_data_words == (v->bases ? 12u : 8u));   /* four more than the program's own */
	CHECK(s->outputs == v->words && s->inputs == (v->bases ? 4u : 2u) && s->vertex_code == pipeline[a->pipe].vertex_code);
	w = memory_in(PVR_ROOM_PROGRAMS, s->vertex_data, 4);
	CHECK(w[2] == vertex[a->pipe].code >> 2 && w[3] == (vertices[a->pipe].program.temps + 1) / 2 * 2);
	w = memory_in(PVR_ROOM_PROGRAMS, (s->record[0] & 0x7ffffff) << 4, 9);
	CHECK(w[0] == fragment[a->pipe].code >> 2);
	fake_bindings(&b, a->vertex_seed);
	if (vertices[a->pipe].program.shared_words != 0) {
		fake_look(&s->vertex, &vertices[a->pipe], &vertex[a->pipe], &b);
	}
	fake_bindings(&b, a->fragment_seed);
	fake_look(&s->fragment, &fragments[a->pipe], &fragment[a->pipe], &b);
	look_coefficients(s->record[3], v, f);
}

static void
test_many(uint32_t n)
{
	static struct pvr_encoder e;
	enum pvr_result result;
	uint64_t root = 0;

	memset(&e, 0, sizeof(e));
	e.viewport = (struct pvr_viewport){ .width = WIDTH, .height = HEIGHT, .far = 1 };
	memset(&asked[0], 0, sizeof(asked[0]));
	draws_make(n, &e);
	WITH_ROOM(&rooms, result, pvr_list_end(&list, &root, say));
	CHECK(result == PVR_OK);
	CHECK(walk_draws(root, 32, 22, look_draw, &n) == n);
}

/* -- what is refused -- */

static void
test_refused(void)
{
	static struct pvr_encoder e;
	const struct pvr_draw good = { .primitive = PVR_TRIANGLES, .numbers = { .count = 3, .instances = 1 } };
	struct pvr_pipeline_state state = { .vertex = &vertex[1], .fragment = &fragment[2] };
	struct pvr_say say_ = { 0 }, *say = &say_;
	struct pvr_pipeline made;
	struct pvr_draw d = good;

	pvr_list_begin(&list, &rooms, WIDTH, HEIGHT, 0);
#define REFUSED(call) do { say->why = NULL; CHECK((call) == PVR_NO && say->why != NULL && list.draws == 0); } while (0)
	REFUSED(pvr_list_draw(&list, &e, &d, say));
	e.pipeline = &pipeline[0];
	list.samples_log2 = 2;
	REFUSED(pvr_list_draw(&list, &e, &d, say));
	list.samples_log2 = 0;
	e.clamps_depth = true;
	REFUSED(pvr_list_draw(&list, &e, &d, say));
	e.clamps_depth = false;
	d.primitive = PVR_PRIMITIVES;
	REFUSED(pvr_list_draw(&list, &e, &d, say));
	d = good;
	d.arguments = 0xb800000002ull;
	REFUSED(pvr_list_draw(&list, &e, &d, say));
	d = good;
	d.indexed = true;
	d.indices = (struct pvr_indices){ .va = 0xb800000002ull, .bytes = 8, .wide = true };
	REFUSED(pvr_list_draw(&list, &e, &d, say));
	d.indices = (struct pvr_indices){ .va = 0xb800000001ull, .bytes = 8 };
	REFUSED(pvr_list_draw(&list, &e, &d, say));
	/* memory of their own that is not there */
	e.pipeline = &pipeline[6];
	REFUSED(pvr_list_draw(&list, &e, &good, say));
	e.pipeline = &pipeline[7];
	REFUSED(pvr_list_draw(&list, &e, &good, say));
	list.pieces = PVR_PIECES_MOST;
	e.pipeline = &pipeline[0];
	memory_more(&rooms, PVR_ROOM_LISTS);
	memory_more(&rooms, PVR_ROOM_GENERAL);
	memory_more(&rooms, PVR_ROOM_PROGRAMS);
	REFUSED(pvr_list_draw(&list, &e, &good, say));

	REFUSED(pvr_pipeline_make(&made, &state, &rooms, say));
	state.vertex = &vertex[2];
	state.samples_log2 = 4;
	REFUSED(pvr_pipeline_make(&made, &state, &rooms, say));
	state.samples_log2 = 0;
	vertices[2].program.vertex.gives_layer = true;
	REFUSED(pvr_pipeline_make(&made, &state, &rooms, say));
	vertices[2].program.vertex.gives_layer = false;
	vertices[2].program.vertex.gives_viewport = true;
	REFUSED(pvr_pipeline_make(&made, &state, &rooms, say));
	vertices[2].program.vertex.gives_viewport = false;
	vertices[2].program.vertex.words = 128;
	REFUSED(pvr_pipeline_make(&made, &state, &rooms, say));
}

/* two draws that differ in nothing: the second says only what it draws */
static void
test_short(void)
{
	static struct pvr_encoder e;
	const struct pvr_draw d = { .primitive = PVR_TRIANGLES, .numbers = { .count = 3, .instances = 1 } };
	enum pvr_result result;
	const uint32_t *first;

	memset(&e, 0, sizeof(e));
	e.pipeline = &pipeline[3];
	e.changed = PVR_CHANGED_ALL;
	e.scissor = (struct pvr_rectangle){ .x1 = WIDTH, .y1 = HEIGHT };
	e.viewport = (struct pvr_viewport){ .width = WIDTH, .height = HEIGHT, .far = 1 };
	/* a vertex shader's atomics are nothing to the kernel, a fragment shader's are, whatever is drawn behind it */
	pvr_list_begin(&list, &rooms, WIDTH, HEIGHT, 0);
	e.pipeline = &pipeline[6];
	e.vertex.scratch = 0xba00000000ull;
	WITH_ROOM(&rooms, result, pvr_list_draw(&list, &e, &d, say));
	CHECK(result == PVR_OK && !list.fragment_atomics);
	e.pipeline = &pipeline[3];
	e.changed = PVR_CHANGED_ALL;
	WITH_ROOM(&rooms, result, pvr_list_draw(&list, &e, &d, say));
	e.pipeline = &pipeline[6];
	e.changed = PVR_CHANGED_ALL;
	WITH_ROOM(&rooms, result, pvr_list_draw(&list, &e, &d, say));
	CHECK(result == PVR_OK && list.fragment_atomics);
	e.pipeline = &pipeline[3];
	e.changed = PVR_CHANGED_ALL;
	pvr_list_begin(&list, &rooms, WIDTH, HEIGHT, 0);
	CHECK(!list.fragment_atomics);
	WITH_ROOM(&rooms, result, pvr_list_draw(&list, &e, &d, say));
	first = list.at;
	WITH_ROOM(&rooms, result, pvr_list_draw(&list, &e, &d, say));
	CHECK(result == PVR_OK && list.at - first == 12);
	/* the same again under the same names */
	first = list.at;
	e.changed = PVR_CHANGED_VERTEX | PVR_CHANGED_FRAGMENT;
	WITH_ROOM(&rooms, result, pvr_list_draw(&list, &e, &d, say));
	CHECK(result == PVR_OK && list.at - first == 12);
}

/* the core starts a fragment shader once for each sample when it reads the pixel or says that it has to; else once */
static void
test_each_sample(void)
{
	struct pvr_fragment_program *f = &fragments[0].program.fragment;
	struct pvr_pipeline_state state = { .vertex = &vertex[0], .fragment = &fragment[0] };
	const struct pvr_fragment_program was = *f;

	for (unsigned i = 0; i < 8; i++) {
		struct pvr_pipeline made;
		enum pvr_result result;
		const uint32_t *w;

		state.samples_log2 = (i & 1) != 0 ? 2 : 0;
		f->each_sample = (i & 2) != 0;
		f->reads_pixel = (i & 4) != 0;
		WITH_ROOM(&rooms, result, pvr_pipeline_make(&made, &state, &rooms, say));
		CHECK(result == PVR_OK);
		w = memory_in(PVR_ROOM_RECORDS, made.record * PVR_RECORD_BYTES, PVR_RECORD_WORDS);
		w = memory_in(PVR_ROOM_PROGRAMS, (w[0] & 0x7ffffff) << 4, PVR_FRAGMENT_PIECE_WORDS);
		CHECK((w[1] & 1) == ((i & 1) != 0 && (i & 6) != 0));
	}
	*f = was;
}

/* a record says of a shader that its triangles may not be merged when it decides anything of its fragments: that they are there,
 * their samples, or only how deep they are (RenderBox's *_depth functions) */
static void
test_decides(void)
{
	struct pvr_fragment_program *f = &fragments[0].program.fragment;
	const struct pvr_pipeline_state state = { .vertex = &vertex[0], .fragment = &fragment[0] };
	const struct pvr_fragment_program was = *f;

	for (unsigned i = 0; i < 8; i++) {
		struct pvr_pipeline made;
		enum pvr_result result;

		f->kills = (i & 1) != 0;
		f->gives_samples = (i & 2) != 0;
		f->gives_depth = (i & 4) != 0;
		f->gives_result = i != 0;
		WITH_ROOM(&rooms, result, pvr_pipeline_make(&made, &state, &rooms, say));
		CHECK(result == PVR_OK);
		CHECK((memory_in(PVR_ROOM_RECORDS, made.record * PVR_RECORD_BYTES, PVR_RECORD_WORDS)[2] & 0x300) == (i != 0 ? 0x200 : 0x100));
	}
	*f = was;
}

void
test_draws(void)
{
	memory_begin(&rooms);
	asked = calloc(DRAWS, sizeof(*asked));
	CHECK(asked != NULL);
	pipelines_make();
	test_many(1);
	test_many(40);
	test_many(DRAWS);
	CHECK(list.vertex_shared == 480 && list.vertex_scratch == 704 && list.fragment_scratch == 3008);
	test_short();
	test_each_sample();
	test_decides();
	test_refused();
	free(asked);
}
