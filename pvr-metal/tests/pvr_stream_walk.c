/* SPDX-License-Identifier: MIT-0 */
/* What the core would make of the words: read here as it reads them, one after the other. */
#include "pvr_stream_test.h"

/* -- small programs -- */

void
walk_loads(struct registers *r, uint32_t code, uint32_t data, uint32_t data_words)
{
	const uint32_t *d;

	CHECK((code & 15) == 0 && (data & 15) == 0 && data_words != 0);
	d = memory_in(PVR_ROOM_PROGRAMS, data, data_words);
	for (uint32_t i = 0;; i++) {
		const uint32_t in = *memory_in(PVR_ROOM_PROGRAMS, code + i * 4, 1);
		const uint32_t at = (in >> 3 & 0xff) * 2, with = in >> 11 & 0xff;
		uint32_t control, count, first;
		const uint32_t *from;

		CHECK(in >> 28 == 0xf && (in & 7) == 0 && (in >> 27 & 1) == 0);
		CHECK(at + 1 < data_words && with < data_words);
		control = d[with];
		count = control & 0x7f;
		first = control >> 13 & 0x1ff;
		CHECK((control >> 28 & 1) == 1 && count >= 1 && count <= 64);
		CHECK((control >> 31 != 0) == ((in >> 26 & 1) != 0));
		from = memory_at((uint64_t)d[at + 1] << 32 | d[at], count);
		for (uint32_t k = 0; k < count; k++) {
			CHECK(first + k < r->n && !r->there[first + k]);
			r->there[first + k] = 1;
			r->word[first + k] = from[k];
		}
		if ((in >> 26 & 1) != 0) {
			return;
		}
	}
}

static void
walk_shared(struct registers *r, uint32_t registers, uint32_t code, uint32_t data, uint32_t data_words)
{
	memset(r, 0, sizeof(*r));
	r->n = registers;
	CHECK(registers <= 512);
	walk_loads(r, code, data, data_words);
}

/* -- draws -- */

/* a list in its pieces, a pair at a time */
struct reader {
	const uint32_t *entry;
	uint32_t pieces, pair;
};

static const uint32_t *
read_pair(struct reader *r)
{
	while (r->pieces != 0 && r->pair == r->entry[1]) {
		r->pieces--;
		r->entry += 2;
		r->pair = 0;
	}
	CHECK(r->pieces != 0 && r->entry[1] <= 256 && (r->entry[0] << 3 & 2047) == 0);
	return memory_in(PVR_ROOM_LISTS, (r->entry[0] << 3) + 8 * r->pair++, 2);
}

static uint64_t
pair_address(const uint32_t *w)
{
	return (uint64_t)w[0] << 2 | (uint64_t)(w[1] & 0xff) << 34;
}

/* the fragment shader a state block names */
static void
walk_fragment(struct seen *s)
{
	const uint32_t at = 4 + (s->state[0] >> 3 & 1) + (s->state[0] >> 4 & 1);
	const uint32_t *record = memory_in(PVR_ROOM_RECORDS, (s->state[at + 1] & 0x7fffffff) * 16, 4);

	memcpy(s->record, record, sizeof(s->record));
	memset(&s->fragment, 0, sizeof(s->fragment));
	if (record[2] >> 27 != 0) {
		walk_shared(&s->fragment, (record[2] >> 27) * 64, record[1] << 4, s->state[at], (record[2] & 0xff) * 4);
	} else {
		CHECK(s->state[at] == 0 && record[1] == 0 && (record[2] & 0xff) == 0);
	}
}

/* the pair that says what is where, and the one that says where */
static void
walk_numbers(struct seen *s, struct reader *r, const uint32_t *w, bool *half)
{
	const uint32_t things = w[1] >> 23 & 3;
	const uint32_t *link = memory_at((uint64_t)w[0] << 3 | (uint64_t)(w[1] & 0x7f) << 35, 2 * things);
	const uint32_t *n, *name = read_pair(r);
	const uint64_t at = pair_address(name);

	/* whole primitives go to each half of the core */
	CHECK((name[1] >> 16) == (s->shape == 0x80 || s->shape == 0x80080 ? 0x100u : s->shape == 0x280080 ? 0xf8u : 0xfcu));
	CHECK(link[0] == 0);
	*half = false;
	switch (link[1]) {
	case 0x10000000:
		CHECK(things == 1);
		s->indexed = false;
		s->arguments = at;
		n = memory_at(at, 4);
		memcpy(s->numbers, n, 16);
		s->numbers[4] = 0;
		return;
	case 0:
		n = memory_at(at, 4);
		s->indices = (uint64_t)n[1] << 32 | n[0];
		s->index_bytes = n[2];
		CHECK(n[3] <= 1);
		s->wide = n[3] == 1;
		s->indexed = true;
		if (things == 1) {
			*half = true;
			return;
		}
		CHECK(link[2] == 4 && link[3] == 0x20000000);
		s->arguments = at + 16;
		break;
	case 0x20000000:
		CHECK(things == 1 && s->indexed);
		s->arguments = at;
		break;
	default:
		CHECK(!"a link");
	}
	memcpy(s->numbers, memory_at(s->arguments, 5), 20);
}

uint32_t
walk_draws(uint64_t root, uint32_t tiles_x, uint32_t tiles_y, void (*draw)(const struct seen *seen, uint32_t n, void *with), void *with)
{
	const uint32_t *top = memory_at(root, 8);
	const uint32_t *count = memory_at((uint64_t)(top[3] & 0xffff) << 32 | top[2], 4);
	struct reader r = { .pieces = count[2] };
	struct seen said = { 0 }, taken = { 0 };
	bool half = false, pending = false, vertices = false, shared = false;
	uint32_t draws = 0;

	CHECK(top[1] >> 8 == 0x20 && top[3] >> 16 == 1);
	r.entry = memory_at((uint64_t)top[0] << 3 | (uint64_t)(top[1] & 0xff) << 35, 2 * count[2]);
	for (;;) {
		const uint32_t *w = read_pair(&r), *next;
		uint32_t words;

		switch (w[1] >> 24) {
		case 0x01:                      /* a state block */
			words = w[1] >> 14 & 0x3ff;
			next = memory_at(pair_address(w), words);
			if (words == 3) {
				CHECK(!half && next[0] == 0x02000000 && next[1] == ((tiles_x - 1) << 18 | (tiles_y - 1)));
				CHECK(r.pieces == 1 && r.pair == r.entry[1]);
				return draws;
			}
			CHECK(words <= PVR_PPP_WORDS_MOST);
			taken.state_words = words;
			memcpy(taken.state, next, words * 4);
			walk_fragment(&taken);
			break;
		case 0x04:                      /* a small program */
			next = read_pair(&r);
			words = (next[1] & 0x3ff) >> 1 << 2;
			if (w[1] >> 23 & 1) {
				CHECK(w[0] == 0x08000000);
				walk_shared(&taken.vertex, (next[1] >> 16) * 64, next[0] << 4, read_pair(&r)[0], words);
				shared = true;
			} else {
				CHECK(next[0] >> 28 == 1);
				taken.outputs = w[0] >> 19 & 0x7f;
				taken.inputs = (next[1] >> 22) * 2;
				taken.vertex_code = (next[0] & 0xfffffff) << 4;
				taken.vertex_data_words = words;
				taken.vertex_data = read_pair(&r)[0];
				vertices = true;
			}
			break;
		case 0x06:                      /* what the vertices are put together to */
			if (half) {
				CHECK(taken.shape == (w[0] & 0x380080) && taken.restart == (w[0] & 0xffc00100) && taken.high == (w[1] & 0xffffff));
			}
			taken.shape = w[0] & 0x380080;
			taken.restart = w[0] & 0xffc00100;
			taken.high = w[1] & 0xffffff;
			walk_numbers(&taken, &r, read_pair(&r), &half);
			CHECK(taken.state_words != 0 && !pending && vertices);
			if (!half) {
				if (!shared) {
					taken.vertex.n = 0;
				}
				draw(&taken, draws++, with);
				vertices = false;
			}
			break;
		case 0x07:
			said.bias[0] = w[0];
			next = read_pair(&r);
			said.bias[1] = next[1];
			said.bias[2] = next[0];
			pending = true;
			break;
		case 0x08:
			said.samples = w[0];
			pending = true;
			break;
		case 0x09:
			next = read_pair(&r);
			CHECK(w[0] <= 1);
			memcpy(w[0] == 0 ? said.scissor : said.viewport, next, 8);
			pending = true;
			break;
		case 0x0a:                      /* now they count */
			CHECK(w[0] == 3);
			memcpy(taken.scissor, said.scissor, sizeof(said.scissor));
			memcpy(taken.viewport, said.viewport, sizeof(said.viewport));
			memcpy(taken.bias, said.bias, sizeof(said.bias));
			taken.samples = said.samples;
			pending = false;
			break;
		default:
			CHECK(!"a pair");
		}
	}
}

/* -- dispatches -- */

static void
walk_group_program(struct seen_dispatch *s, uint32_t data, uint32_t code, uint32_t data_words)
{
	const uint32_t *d = memory_in(PVR_ROOM_PROGRAMS, data, data_words);
	uint32_t in = *memory_in(PVR_ROOM_PROGRAMS, code, 1), at, first;
	bool started = false;

	/* a setup goes on, an instance jumps */
	CHECK(in >> 16 == 0xdcb4);
	first = in & 0xffff;
	s->own = s->ids = false;
	for (uint32_t i = 1; i < first; i++) {
		in = *memory_in(PVR_ROOM_PROGRAMS, code + i * 4, 1);
		at = (in >> 3 & 0xff) * 2;
		if ((in & 7) == 1) {
			CHECK((in >> 11 & 0xff) == 0 && at == 192 && d[0] == 0x80000347);
			s->own = true;
			continue;
		}
		CHECK((in & 7) == 2 && (in >> 26 & 1) == 1);
		s->setup = d[at] << 2;
		s->setup_temps_high = d[at + 1];
		started = true;
	}
	CHECK(started);
	for (uint32_t i = first;; i++) {
		in = *memory_in(PVR_ROOM_PROGRAMS, code + i * 4, 1);
		if (in == 0xd2800000) {
			return;
		}
		at = (in >> 3 & 0xff) * 2;
		if ((in & 7) == 1) {
			CHECK(at == 192 && d[in >> 11 & 0xff] == 0x80000043);
			s->ids = true;
			continue;
		}
		CHECK((in & 7) == 2 && at + 1 < data_words);
		s->meets = (d[at] >> 30 & 1) != 0;
		s->shader = d[at] << 2;
		s->temps_high = d[at + 1];
	}
}

uint32_t
walk_grid(uint64_t list, const struct pvr_grid_parts *parts, void (*dispatch)(const struct seen_dispatch *seen, uint32_t n, void *with),
    void *with, uint32_t *fences_at_the_end)
{
	struct seen_dispatch s = { 0 };
	uint32_t n = 0;

	for (uint64_t at = list;;) {
		const uint32_t kind = *memory_at(at, 1) >> 28;
		const bool indirect = (kind & 0xe) == 2;
		const uint32_t words = (kind & 0xc) == 4 ? 2 : indirect ? 7 : 8;
		const uint32_t *w = memory_at(at, words);
		const uint32_t data_words = (w[0] >> 1 & 0x3f) * 4;

		if (words == 2) {
			CHECK((w[1] & 2047) == 0);
			at = (uint64_t)(w[0] & 0xffff) << 32 | w[1];
			continue;
		}
		/* no block goes over the end of its piece, and a link has to fit behind it */
		CHECK((at & 2047) + words * 4 <= 2048);
		at += words * 4;
		if ((kind & 0xc) == 0xc) {
			CHECK((w[1] & ~15u) == parts->fence_data && w[2] == parts->fence_code && (w[0] >> 27 & 1) == 1);
			CHECK(memory_in(PVR_ROOM_PROGRAMS, parts->fence_data, 4)[0] == 1);
			s.fences++;
			if ((kind & 1) != 0) {
				*fences_at_the_end = s.fences;
				return n;
			}
			continue;
		}
		if ((w[0] & 1) == 0) {          /* once, for the registers */
			const uint32_t registers = (w[6] & 0x7ff) * 16;

			if ((w[1] & ~15u) == parts->flush_data) {
				CHECK(w[2] == parts->flush_code && registers == 16 && (w[1] >> 2 & 3) == 2 && data_words == 8);
				CHECK((*memory_in(PVR_ROOM_PROGRAMS, parts->flush_code, 1) & 7) == 0);
				s.flushes++;
				continue;
			}
			CHECK((w[1] >> 2 & 3) == 0);
			walk_shared(&s.shared, registers, w[2], w[1] & ~15u, data_words);
			s.shared_blocks++;
			continue;
		}
		memcpy(s.block, w, words * 4);
		s.arguments = indirect ? (uint64_t)w[3] << 32 | w[4] : 0;
		for (uint32_t i = 0; i < 3; i++) {
			s.groups[i] = indirect ? memory_at(s.arguments, 3)[i] : w[3 + i] + 1;
			s.size[i] = (w[words - 1] >> (20 - 10 * i) & 0x3ff) + 1;
		}
		walk_group_program(&s, w[1], w[2], data_words);
		if (s.shared_blocks == 0) {
			memset(&s.shared, 0, sizeof(s.shared));
		}
		dispatch(&s, n++, with);
		s.shared_blocks = s.fences = s.flushes = 0;
	}
}
