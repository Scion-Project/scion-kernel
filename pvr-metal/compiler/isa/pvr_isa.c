/* SPDX-License-Identifier: MIT-0 */
/* The tables of pvr_isa_tables.c gone through: fields to words, words to fields. See pvr_isa.h. */
#include <string.h>
#include "pvr_isa.h"
#include "pvr_isa_tables.h"

#define LAST    0x80000000u

/* which bits of the words the number has, up to its width */
static void
number_bits(const struct pvr_isa_number *f, uint32_t value, uint32_t bits[PVR_ISA_WORDS])
{
	for (unsigned i = 0; i < f->width; i++) {
		if (value >> i & 1) {
			bits[f->bit[i] / 32] |= 1u << (f->bit[i] % 32);
		}
	}
}

static uint32_t
all_ones(unsigned width)
{
	return width >= 32 ? 0xffffffffu : (1u << width) - 1;
}

/* the entries of the field that starts at `i`: up to where */
static unsigned
list_end(const struct pvr_isa_kind *k, unsigned i)
{
	unsigned end = i;

	while (end < k->n_values && k->values[end].field == k->values[i].field) {
		end++;
	}
	return end;
}

static const struct pvr_isa_number *
number_of(const struct pvr_isa_kind *k, unsigned field)
{
	for (unsigned i = 0; i < k->n_numbers; i++) {
		if (k->numbers[i].field == field) {
			return &k->numbers[i];
		}
	}
	return NULL;
}

bool
pvr_isa_has(enum pvr_kind kind, enum pvr_field field)
{
	if ((unsigned)kind >= PVR_KINDS) {
		return false;
	}
	for (unsigned i = 0; i < pvr_isa_kinds[kind].n_values; i++) {
		if (pvr_isa_kinds[kind].values[i].field == field) {
			return true;
		}
	}
	return number_of(&pvr_isa_kinds[kind], field) != NULL;
}

/* the words with nothing left out and no last bit. false: something cannot be said */
static bool
all_words(const struct pvr_isa_kind *k, const struct pvr_instruction *in, uint32_t words[PVR_ISA_WORDS])
{
	memcpy(words, k->fixed, sizeof(k->fixed));
	for (unsigned i = 0; i < k->n_numbers; i++) {
		const struct pvr_isa_number *f = &k->numbers[i];
		uint32_t bits[PVR_ISA_WORDS] = { 0 };
		if ((in->field[f->field] & ~all_ones(f->width)) != 0) {
			return false;
		}
		number_bits(f, in->field[f->field], bits);
		for (unsigned w = 0; w < k->words; w++) {
			words[w] ^= bits[w];
		}
	}
	for (unsigned i = 0, end; i < k->n_values; i = end) {
		const struct pvr_isa_value *v = NULL;
		end = list_end(k, i);
		for (unsigned j = i; j < end; j++) {
			if (k->values[j].value == in->field[k->values[j].field]) {
				v = &k->values[j];
			}
		}
		if (v == NULL || (v->room != PVR_NO_INDEX && (in->field[v->field + 1u] & ~all_ones(v->room)) != 0)) {
			return false;
		}
		for (unsigned w = 0; w < k->words; w++) {
			words[w] ^= v->flip[w];
		}
	}
	return true;
}

unsigned
pvr_isa_encode(const struct pvr_instruction *in, uint32_t words[PVR_ISA_WORDS])
{
	const struct pvr_isa_kind *k;
	uint32_t all[PVR_ISA_WORDS];
	unsigned n;

	if ((unsigned)in->kind >= PVR_KINDS) {
		return 0;
	}
	k = &pvr_isa_kinds[in->kind];
	for (unsigned f = 0; f < PVR_FIELDS; f++) {
		if (in->field[f] != 0 && !pvr_isa_has(in->kind, (enum pvr_field)f)) {
			return 0;
		}
	}
	if (!all_words(k, in, all)) {
		return 0;
	}
	for (n = k->words; n > 1 && all[n - 1] == k->left_out[n - 1]; n--) {
	}
	all[n - 1] |= LAST;
	memcpy(words, all, n * sizeof(words[0]));
	return n;
}

/* the value of the list from..to whose bits the words have: all that the list can turn over, but for those a bank leaves
 * to the register's number. NULL: none */
static const struct pvr_isa_value *
value_in(const struct pvr_isa_kind *k, unsigned from, unsigned to, const uint32_t words[PVR_ISA_WORDS])
{
	uint32_t looked_at[PVR_ISA_WORDS] = { 0 };

	for (unsigned i = from; i < to; i++) {
		for (unsigned w = 0; w < k->words; w++) {
			looked_at[w] |= k->values[i].flip[w] ^ k->values[from].flip[w];
		}
	}
	for (unsigned i = from; i < to; i++) {
		const struct pvr_isa_value *v = &k->values[i];
		uint32_t index[PVR_ISA_WORDS] = { 0 }, off = 0;
		if (v->room != PVR_NO_INDEX && v->room != 0) {
			number_bits(number_of(k, v->field + 1u), all_ones(v->room), index);
		}
		for (unsigned w = 0; w < k->words; w++) {
			off |= (words[w] ^ k->fixed[w] ^ v->flip[w]) & looked_at[w] & ~index[w];
		}
		if (off == 0) {
			return v;
		}
	}
	return NULL;
}

unsigned
pvr_isa_decode(const uint32_t *words, unsigned n, struct pvr_instruction *out)
{
	unsigned length = 1;

	while (length <= n && length <= PVR_ISA_WORDS && !(words[length - 1] & LAST)) {
		length++;
	}
	if (length > n || length > PVR_ISA_WORDS) {
		return 0;
	}
	for (unsigned kind = 0; kind < PVR_KINDS; kind++) {
		const struct pvr_isa_kind *k = &pvr_isa_kinds[kind];
		struct pvr_instruction in = { .kind = (enum pvr_kind)kind };
		uint32_t all[PVR_ISA_WORDS], again[PVR_ISA_WORDS];
		bool known = length <= k->words;
		if (!known) {
			continue;
		}
		memcpy(all, k->left_out, sizeof(all));
		memcpy(all, words, length * sizeof(all[0]));
		all[length - 1] &= ~LAST;
		for (unsigned i = 0, end; i < k->n_values && known; i = end) {
			const struct pvr_isa_value *v;
			end = list_end(k, i);
			v = value_in(k, i, end, all);
			known = v != NULL;
			if (known) {
				in.field[v->field] = v->value;
				for (unsigned w = 0; w < k->words; w++) {
					all[w] ^= v->flip[w];
				}
			}
		}
		for (unsigned i = 0; i < k->n_numbers && known; i++) {
			const struct pvr_isa_number *f = &k->numbers[i];
			for (unsigned b = 0; b < f->width; b++) {
				in.field[f->field] |= ((all[f->bit[b] / 32] ^ k->fixed[f->bit[b] / 32]) >> (f->bit[b] % 32) & 1) << b;
			}
		}
		/* bits that belong to no field, a word too many: only what comes out the same again is an instruction */
		if (known && pvr_isa_encode(&in, again) == length && memcmp(again, words, length * sizeof(again[0])) == 0) {
			*out = in;
			return length;
		}
	}
	return 0;
}
