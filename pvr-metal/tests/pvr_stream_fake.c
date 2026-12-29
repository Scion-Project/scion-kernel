/* SPDX-License-Identifier: MIT-0 */
#include "pvr_stream_test.h"

#include "hakios.pvr_scratch.h"

static uint32_t
buffer_low(uint32_t seed, uint32_t i)
{
	return seed * 0x1010u + i * 16;
}

void
fake_bindings(struct pvr_bindings *b, uint32_t seed)
{
	memset(b, 0, sizeof(*b));
	for (uint32_t i = 0; i < PVR_BUFFERS_MOST; i++) {
		b->buffer[i] = 0xb9ull << 32 | buffer_low(seed, i);
		b->buffer_bytes[i] = seed * 100 + i;
	}
	b->scratch = 0xba12340000ull;
}

void
fake_make(struct fake *fake, uint32_t seed, uint32_t n)
{
	struct pvr_program *p = &fake->program;
	uint32_t at = 0;

	memset(fake, 0, sizeof(*fake));
	*p = (struct pvr_program){ .words = fake->words, .count = 1 + seed % 300, .temps = seed % 60, .shared = fake->shared, .shared_words = n };
	for (uint32_t i = 0; i < p->count; i++) {
		fake->words[i] = seed << 16 | i;
	}
	if (seed % 5 == 0 && n >= 2) {
		p->tables = fake->tables;
		p->table_bytes = sizeof(fake->tables) - 4;
		for (uint32_t i = 0; i < 8; i++) {
			fake->tables[i] = ~seed + i;
		}
		fake->shared[p->n_shared++] = (struct pvr_shared){ .kind = PVR_SHARED_TABLES, .at = 0, .words = 2 };
		at = 2;
	}
	while (at < n) {
		struct pvr_shared *s = &fake->shared[p->n_shared++];

		if ((at + seed) % 3 == 0 && at + 2 <= n) {
			*s = (struct pvr_shared){ .kind = at % 2 ? PVR_SHARED_BUFFER : PVR_SHARED_CONSTANTS, .index = at % PVR_BUFFERS_MOST, .words = 2 };
		} else if ((at + seed) % 3 == 1) {
			*s = (struct pvr_shared){ .kind = PVR_SHARED_BUFFER_BYTES, .index = at % PVR_BUFFERS_MOST, .words = 1 };
		} else {
			*s = (struct pvr_shared){ .kind = PVR_SHARED_NUMBER, .index = seed * 7 + at, .words = 1 };
		}
		s->at = at;
		at += s->words;
	}
}

void
fake_look(const struct registers *r, const struct fake *fake, const struct pvr_shader *shader, const struct pvr_bindings *b)
{
	const struct pvr_program *p = &fake->program;

	CHECK(r->n >= p->shared_words);
	for (uint32_t i = 0; i < p->n_shared; i++) {
		const struct pvr_shared *s = &fake->shared[i];
		const uint32_t *word = &r->word[s->at];

		for (uint32_t k = 0; k < s->words; k++) {
			CHECK(r->there[s->at + k]);
		}
		switch (s->kind) {
		case PVR_SHARED_BUFFER:
		case PVR_SHARED_CONSTANTS:
			CHECK(word[0] == (uint32_t)b->buffer[s->index] && word[1] == 0xb9);
			break;
		case PVR_SHARED_BUFFER_BYTES:
			CHECK(word[0] == b->buffer_bytes[s->index]);
			break;
		case PVR_SHARED_NUMBER:
			CHECK(word[0] == s->index);
			break;
		case PVR_SHARED_TABLES:
			CHECK(((uint64_t)word[1] << 32 | word[0]) == shader->tables);
			CHECK(memcmp(memory_at(shader->tables, p->table_bytes / 4), fake->tables, p->table_bytes) == 0);
			break;
		default:
			break;
		}
	}
}

void
fake_link(struct fake *vertex, struct fake *fragment, uint32_t smooth, uint32_t flat, uint32_t linear)
{
	static const enum pvr_input_kind kinds[3] = { PVR_INPUT_SMOOTH, PVR_INPUT_FLAT, PVR_INPUT_LINEAR };
	const uint32_t words[3] = { smooth, flat, linear };
	struct pvr_vertex_program *v = &vertex->program.vertex;
	struct pvr_fragment_program *f = &fragment->program.fragment;
	uint32_t at = PVR_POSITION_WORDS, to = 0;
	uint8_t slot = 32, first;

	v->output[v->n_outputs++] = (struct pvr_output){ .slot = 0, .parts = PVR_POSITION_WORDS };
	if (smooth != 0) {
		f->input[f->n_inputs++] = (struct pvr_input){ .kind = PVR_INPUT_OVER_W, .parts = 1, .at = (uint8_t)to++ };
	}
	for (uint32_t kind = 0; kind < 3; kind++) {
		first = v->n_outputs;
		for (uint32_t left = words[kind]; left != 0; slot++) {
			const uint8_t most = 1 + slot * 7 % 4, parts = left > most ? most : (uint8_t)left;

			v->output[v->n_outputs++] = (struct pvr_output){ .slot = slot, .parts = parts, .at = (uint8_t)at };
			f->input[f->n_inputs++] = (struct pvr_input){ .kind = kinds[kind], .slot = slot, .parts = parts, .at = (uint8_t)to };
			at += parts;
			to += parts;
			left -= parts;
		}
		/* for some the first of a kind is behind all others of it: next to each other among the coefficients, and not in the vertex */
		for (uint32_t k = first + 1u; k < v->n_outputs && (smooth + flat + linear) % 2 == 0; k++) {
			v->output[k].at -= v->output[first].parts;
			v->output[first].at += v->output[k].parts;
		}
	}
	v->smooth = (uint8_t)smooth;
	v->flat = (uint8_t)flat;
	v->linear = (uint8_t)linear;
	v->words = at;
	f->coefficients = to;
	f->gives_result = true;
	f->targets = 1;
}
