/* SPDX-License-Identifier: MIT-0 */
#include "compare.h"

#include "util/half_float.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/* How far a number may be from Apple's. The two GPUs filter textures with weights of their own, round halves differently and have
 * their own square roots; a target of 8 bits hides less than a step of that, one of halves shows all of it */
#define LOOK_UNORM8     (2.01f / 255)
#define LOOK_SMALL      0.004f
#define LOOK_RELATIVE   0.01f

enum look_kind { LOOK_UNORM, LOOK_FLOAT, LOOK_WHOLE };

struct look_texel {
	enum look_kind kind;
	unsigned parts;
	float part[4];
};

/* a pixel of two bytes: so many bits for each part, from the lowest on */
static struct look_texel
look_small(const uint8_t *at, const uint8_t bits[4])
{
	struct look_texel t = { LOOK_UNORM, 0, { 0 } };
	uint32_t word = at[0] | (uint32_t)at[1] << 8;

	for (; t.parts < 4 && bits[t.parts] != 0; t.parts++) {
		const uint32_t most = (1u << bits[t.parts]) - 1;

		t.part[t.parts] = (float)(word & most) / (float)most;
		word >>= bits[t.parts];
	}
	return t;
}

static struct look_texel
look_texel(uint64_t format, const uint8_t *at)
{
	struct look_texel t = { LOOK_UNORM, 4, { 0 } };
	uint32_t word;

	switch (format) {
	case 1: case 10: case 11: t.parts = 1; t.part[0] = at[0] / 255.0f; return t;
	case 30: case 31: t.parts = 2; t.part[0] = at[0] / 255.0f; t.part[1] = at[1] / 255.0f; return t;
	case 40: return look_small(at, (const uint8_t[4]){ 5, 6, 5, 0 });
	case 41: return look_small(at, (const uint8_t[4]){ 1, 5, 5, 5 });
	case 42: return look_small(at, (const uint8_t[4]){ 4, 4, 4, 4 });
	case 43: return look_small(at, (const uint8_t[4]){ 5, 5, 5, 1 });
	case 25: t.kind = LOOK_FLOAT; t.parts = 1; break;
	case 65: t.kind = LOOK_FLOAT; t.parts = 2; break;
	case 115: t.kind = LOOK_FLOAT; break;
	case 55: case 252: t.kind = LOOK_FLOAT; t.parts = 1; memcpy(t.part, at, 4); return t;
	case 125: t.kind = LOOK_FLOAT; memcpy(t.part, at, 16); return t;
	case 90: case 94:
		memcpy(&word, at, 4);
		for (unsigned i = 0; i < 4; i++) {
			t.part[i] = i < 3 ? (float)(word >> 10 * i & 1023) / 1023 : (float)(word >> 30) / 3;
		}
		return t;
	/* Display P3's wide ones: three of ten bits, or four with six empty bits below each */
	case 554: case 555:
		memcpy(&word, at, 4);
		t.parts = 3;
		for (unsigned i = 0; i < 3; i++) {
			t.part[i] = (float)(word >> 10 * i & 1023) / 1023;
		}
		return t;
	case 552: case 553:
		for (unsigned i = 0; i < 4; i++) {
			t.part[i] = (float)((at[2 * i] | at[2 * i + 1] << 8) >> 6) / 1023;
		}
		return t;
	case 113: case 114:
		t.kind = LOOK_WHOLE;
		for (unsigned i = 0; i < 4; i++) {
			uint16_t half;

			memcpy(&half, at + 2 * i, 2);
			t.part[i] = format == 113 ? half : (int16_t)half;
		}
		return t;
	default:
		for (unsigned i = 0; i < 4; i++) {
			t.part[i] = at[i] / 255.0f;
		}
		return t;
	}
	for (unsigned i = 0; i < t.parts; i++) {
		uint16_t half;

		memcpy(&half, at + 2 * i, 2);
		/* Apple's GPU stores what is too big as the biggest half, ours as endless */
		t.part[i] = _mesa_half_to_float(half);
		t.part[i] = isinf(t.part[i]) ? copysignf(65504, t.part[i]) : t.part[i];
	}
	return t;
}

/* 1: as far off as is allowed */
static float
look_far(enum look_kind kind, float is, float should)
{
	if (is == should || (isnan(is) && isnan(should))) {
		return 0;
	}
	if (isnan(is) || isnan(should) || isinf(is) || isinf(should)) {
		return 1000;
	}
	/* 16 bits of what was a float are one off now and then */
	if (kind == LOOK_WHOLE) {
		return fabsf(is - should) / (1.01f + 0.002f * fabsf(should));
	}
	return fabsf(is - should) / (kind == LOOK_UNORM ? LOOK_UNORM8 : LOOK_SMALL + LOOK_RELATIVE * fabsf(should));
}

unsigned compare_lines;

static void
look_at(struct compare_seen *seen, float far, uint32_t at)
{
	seen->parts++;
	seen->wrong += far > 1;
	if (far > seen->worst) {
		seen->worst = far;
		seen->at = at;
	}
}

static void
look_say(char *to, size_t room, const struct look_texel *t)
{
	size_t n = 0;

	for (unsigned i = 0; i < t->parts && n < room; i++) {
		n += (size_t)snprintf(to + n, room - n, "%s%.3g", i != 0 ? " " : "", t->part[i]);
	}
}

void
compare_texels(const struct NmbTextureDescriptor *t, const uint8_t *is, const uint8_t *should, struct compare_seen *seen)
{
	const uint32_t each = compare_texel(t->format), n = (uint32_t)(compare_place(t, compare_layers(t), 0) / each);
	struct look_texel a, b;

	*seen = (struct compare_seen){ 0 };
	for (uint32_t i = 0; i < n; i++) {
		float far = 0;
		bool open = false;

		a = look_texel(t->format, is + i * each);
		b = look_texel(t->format, should + i * each);
		for (unsigned k = 0; k < a.parts; k++) {
			const float apart = look_far(a.kind, a.part[k], b.part[k]);
			/* most of Apple's shaders promise that this does not happen ("fast math"), and then every answer is right */
			const bool any = apart > 1 && isnan(b.part[k]);

			far = fmaxf(far, any ? 0 : apart);
			open = open || any;
		}
		seen->open += open;
		look_at(seen, far, i);
		if (far > 1 && seen->wrong <= compare_lines) {
			look_say(seen->is, sizeof(seen->is), &a);
			look_say(seen->should, sizeof(seen->should), &b);
			printf("\t%u %u: %s, not %s\n", (unsigned)(i % t->width), (unsigned)(i / t->width), seen->is, seen->should);
		}
	}
	a = look_texel(t->format, is + seen->at * each);
	b = look_texel(t->format, should + seen->at * each);
	look_say(seen->is, sizeof(seen->is), &a);
	look_say(seen->should, sizeof(seen->should), &b);
}

/* -- buffers -- */

static float
look_word(uint32_t is, uint32_t should)
{
	float a, b, best, far = 0;

	if (is == should) {
		return 0;
	}
	memcpy(&a, &is, 4);
	memcpy(&b, &should, 4);
	/* a small number that is no float would be next to any other */
	best = fabsf(b) > 1e-20f || fabsf(a) > 1e-20f ? look_far(LOOK_FLOAT, a, b) : 1000;
	for (unsigned i = 0; i < 2; i++) {
		const uint16_t x = (uint16_t)(is >> 16 * i), y = (uint16_t)(should >> 16 * i);

		far = fmaxf(far, x == y ? 0 : (x & 0x7c00) == 0 && (y & 0x7c00) == 0 ? 1000 : look_far(LOOK_FLOAT, _mesa_half_to_float(x), _mesa_half_to_float(y)));
	}
	return fminf(best, far);
}

void
compare_words(const uint8_t *is, const uint8_t *should, uint32_t bytes, struct compare_seen *seen)
{
	uint32_t a, b;

	*seen = (struct compare_seen){ 0 };
	for (uint32_t i = 0; i + 4 <= bytes; i += 4) {
		memcpy(&a, is + i, 4);
		memcpy(&b, should + i, 4);
		look_at(seen, look_word(a, b), i / 4);
		if (look_word(a, b) > 1 && seen->wrong <= compare_lines) {
			float x, y;

			memcpy(&x, &a, 4);
			memcpy(&y, &b, 4);
			printf("\t%u: %08x %g, not %08x %g\n", i / 4, a, x, b, y);
		}
	}
	memcpy(&a, is + 4 * seen->at, 4);
	memcpy(&b, should + 4 * seen->at, 4);
	snprintf(seen->is, sizeof(seen->is), "%08x", a);
	snprintf(seen->should, sizeof(seen->should), "%08x", b);
}

/* -- pictures -- */

static void
look_pixel(FILE *f, uint64_t format, const uint8_t *at)
{
	const struct look_texel t = look_texel(format, at);
	const bool turned = format == 80 || format == 81 || format == 94;

	for (unsigned i = 0; i < 3; i++) {
		const float part = t.part[t.parts < 3 ? 0 : turned ? 2 - i : i];

		fputc((int)lrintf(255 * (part > 0 ? part < 1 ? part : 1 : 0)), f);
	}
}

bool
compare_show(const char *path, const struct NmbTextureDescriptor *t, const uint8_t *is, const uint8_t *should)
{
	const uint32_t each = compare_texel(t->format);
	FILE *f = fopen(path, "wb");

	if (f == NULL) {
		return false;
	}
	fprintf(f, "P6\n%u %u\n255\n", (unsigned)t->width * 2, (unsigned)t->height);
	for (uint64_t y = 0; y < t->height; y++) {
		for (uint64_t x = 0; x < 2 * t->width; x++) {
			look_pixel(f, t->format, (x < t->width ? is : should) + (y * t->width + x % t->width) * each);
		}
	}
	return fclose(f) == 0;
}
