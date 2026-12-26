/* SPDX-License-Identifier: MIT-0 */
#include "compare_case.h"

#include <stdlib.h>
#include <string.h>

#define COMPARE_ALIGN   16u     /* pieces start at such a place: their bytes can be looked at as structures */

static uint32_t
compare_padded(uint32_t n)
{
	return (n + COMPARE_ALIGN - 1) & ~(COMPARE_ALIGN - 1);
}

/* -- textures. The numbers are MTLPixelFormat's and MTLTextureType's -- */

uint32_t
compare_texel(uint64_t format)
{
	switch (format) {
	case 1: case 10: case 11: case 12: case 13: case 14: case 253: return 1;
	case 20: case 22: case 23: case 24: case 25: case 30: case 31: case 32: case 33: case 34: case 40: case 41: case 42: case 43: case 250: return 2;
	case 53: case 54: case 55: case 60: case 62: case 63: case 64: case 65: case 70: case 71: case 72: case 73: case 74: case 80: case 81:
	case 90: case 91: case 92: case 93: case 94: case 252: case 554: case 555: return 4;
	case 103: case 104: case 105: case 110: case 112: case 113: case 114: case 115: case 552: case 553: return 8;
	case 123: case 124: case 125: return 16;
	default: return 0;
	}
}

void
compare_level(const struct NmbTextureDescriptor *t, uint32_t level, uint64_t size[3])
{
	size[0] = t->width >> level > 1 ? t->width >> level : 1;
	size[1] = t->height >> level > 1 ? t->height >> level : 1;
	size[2] = t->depth >> level > 1 ? t->depth >> level : 1;
}

uint32_t
compare_layers(const struct NmbTextureDescriptor *t)
{
	return (uint32_t)t->array_length * (t->type == 5 || t->type == 6 ? 6 : 1);
}

uint64_t
compare_place(const struct NmbTextureDescriptor *t, uint32_t layer, uint32_t level)
{
	uint64_t all = 0, before = 0;

	for (uint32_t i = 0; i < t->levels; i++) {
		uint64_t size[3];

		before = i == level ? all : before;
		compare_level(t, i, size);
		all += size[0] * size[1] * size[2] * compare_texel(t->format);
	}
	return all * layer + before;
}

/* -- the file -- */

void
compare_put(FILE *f, uint32_t kind, uint32_t stage, uint32_t index, const void *bytes, uint32_t n, const void *more, uint32_t more_n)
{
	static const uint8_t nothing[COMPARE_ALIGN];
	const struct compare_piece piece = { kind, stage, index, n + more_n };

	fwrite(&piece, sizeof(piece), 1, f);
	if (n != 0) {
		fwrite(bytes, 1, n, f);
	}
	if (more_n != 0) {
		fwrite(more, 1, more_n, f);
	}
	fwrite(nothing, 1, compare_padded(n + more_n) - (n + more_n), f);
}

bool
compare_open(struct compare_case *c, const char *path)
{
	FILE *f = fopen(path, "rb");
	long n;

	*c = (struct compare_case){ 0 };
	if (f == NULL) {
		return false;
	}
	if (fseek(f, 0, SEEK_END) == 0 && (n = ftell(f)) > 0 && (c->bytes = malloc((size_t)n)) != NULL) {
		rewind(f);
		c->n = fread(c->bytes, 1, (size_t)n, f);
	}
	fclose(f);
	return c->n != 0;
}

void
compare_close(struct compare_case *c)
{
	free(c->bytes);
	*c = (struct compare_case){ 0 };
}

const struct compare_piece *
compare_next(const struct compare_case *c, const struct compare_piece *after)
{
	const uint8_t *at = after == NULL ? c->bytes : (const uint8_t *)(after + 1) + compare_padded(after->bytes);
	const size_t left = c->n - (size_t)(at - c->bytes);
	const struct compare_piece *piece = (const struct compare_piece *)at;

	return left < sizeof(*piece) || left - sizeof(*piece) < compare_padded(piece->bytes) ? NULL : piece;
}

const struct compare_piece *
compare_find(const struct compare_case *c, uint32_t kind, uint32_t stage, uint32_t index)
{
	const struct compare_piece *p = NULL;

	while ((p = compare_next(c, p)) != NULL && (p->kind != kind || p->stage != stage || p->index != index)) {
	}
	return p;
}
