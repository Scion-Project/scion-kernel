/* SPDX-License-Identifier: MIT-0 */
/*
 * pvr-compare's own parts, and cases for the tool with the repository's shaders.
 *
 *	compare_test                    the format of cases, and what is far from Apple's and what is not
 *	compare_test AIR TO             cases into TO, whose pictures and numbers are worked out here: a rectangle with a texture
 *	                                and a tint, drawn over what is there; a kernel. Each as it has to be, and changed
 */
#include "compare.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define TEST_SIDE       16u
#define TEST_GROUPS     4u
#define TEST_GROUP      8u

static unsigned checks, wrong;

static void
test_check(bool good, const char *what, unsigned at)
{
	checks++;
	if (!good) {
		wrong++;
		fprintf(stderr, "compare-test: wrong: %s (%u)\n", what, at);
	}
}

/* -- the file -- */

static void
test_file(const char *path)
{
	static const uint8_t bytes[40] = { 1, 2, 3 }, more[3] = { 9, 8, 7 };
	const struct compare_piece *p;
	struct compare_case c;
	FILE *f = fopen(path, "wb");

	compare_put(f, COMPARE_BUFFER, COMPARE_VERTEX, 5, bytes, 7, more, 3);
	compare_put(f, COMPARE_BUFFER, COMPARE_FRAGMENT, 5, bytes, 32, NULL, 0);
	compare_put(f, COMPARE_BUFFER | COMPARE_AFTER, COMPARE_FRAGMENT, 5, bytes + 1, 4, NULL, 0);
	fclose(f);
	test_check(compare_open(&c, path) && c.n == 3 * 16 + 16 + 32 + 16, "a file of whole pieces", (unsigned)c.n);
	p = compare_find(&c, COMPARE_BUFFER, COMPARE_VERTEX, 5);
	test_check(p != NULL && p->bytes == 10 && memcmp(p + 1, bytes, 7) == 0 && memcmp((const uint8_t *)(p + 1) + 7, more, 3) == 0, "a piece in two parts", 0);
	p = compare_find(&c, COMPARE_BUFFER, COMPARE_FRAGMENT, 5);
	test_check(p != NULL && p->bytes == 32 && compare_next(&c, p) == compare_find(&c, COMPARE_BUFFER | COMPARE_AFTER, COMPARE_FRAGMENT, 5), "what is behind it", 0);
	test_check(compare_find(&c, COMPARE_BUFFER, COMPARE_FRAGMENT, 4) == NULL && compare_find(&c, COMPARE_TEXTURE, COMPARE_FRAGMENT, 5) == NULL, "no such piece", 0);
	/* a piece that ends behind the file is none */
	c.n -= 1;
	test_check(compare_find(&c, COMPARE_BUFFER | COMPARE_AFTER, COMPARE_FRAGMENT, 5) == NULL, "a file cut off", 0);
	compare_close(&c);
}

static void
test_places(void)
{
	const struct NmbTextureDescriptor flat = { 2, 80, 16, 8, 1, 3, 1, 1, 0, 0 }, cube = { 5, 80, 8, 8, 1, 1, 1, 1, 0, 0 }, box = { 7, 10, 8, 8, 8, 2, 1, 1, 0, 0 };
	uint64_t size[3];

	test_check(compare_place(&flat, 0, 1) == 16 * 8 * 4 && compare_place(&flat, 0, 2) == 16 * 8 * 4 + 8 * 4 * 4, "where levels start", 0);
	test_check(compare_place(&flat, 1, 0) == 4 * (128 + 32 + 8), "all of a texture", 0);
	test_check(compare_layers(&cube) == 6 && compare_place(&cube, 6, 0) == 6 * 64 * 4, "a cube's sides", 0);
	test_check(compare_place(&box, 1, 0) == 512 + 64, "a texture with depth", 0);
	compare_level(&flat, 4, size);
	test_check(size[0] == 1 && size[1] == 1 && size[2] == 1, "no side is less than one", 0);
}

/* -- near and far -- */

static float
test_texel(uint64_t format, const void *is, const void *should, struct compare_seen *seen)
{
	const struct NmbTextureDescriptor one = { 2, format, 1, 1, 1, 1, 1, 1, 0, 0 };

	compare_texels(&one, is, should, seen);
	return seen->worst;
}

static void
test_far(void)
{
	static const uint8_t bytes[3][4] = { { 100, 100, 100, 255 }, { 102, 99, 100, 255 }, { 100, 100, 100, 252 } };
	static const uint8_t small[3][4] = { { 0x20, 0x43, 0, 0 }, { 0x20, 0x43, 191, 128 }, { 0x21, 0x43, 0, 0 } };
	static const uint16_t halves[5][4] = { { 0x3c00, 0x7e00, 0x4900, 0 }, { 0x3c08, 0x7e01, 0x4908, 0 }, { 0x3c10, 0x7e00, 0x4900, 0 },
	    { 0x3c00, 0x3c00, 0x4900, 0 }, { 0x4000, 0x3c00, 0x4900, 0 } };
	static const uint16_t near[3][4] = { { 5, 0, 300, 0x7e00 }, { 6, 1, 299, 0x7e01 }, { 5, 0, 302, 0x7e00 } };
	const float floats[4] = { 1000, 1009, 1.1f, 1.122f };
	const uint32_t whole[4] = { 5, 6, 0x00010002, 0x00010003 };
	struct compare_seen seen;
	uint32_t words[2][4];

	test_check(test_texel(80, bytes[1], bytes[0], &seen) <= 1 && seen.wrong == 0, "two steps of 255", 0);
	test_check(test_texel(80, bytes[2], bytes[0], &seen) > 1 && seen.wrong == 1 && seen.parts == 1, "three steps of 255", 0);
	/* two bytes a pixel: what is behind them is not looked at, and a step of the lowest part is seen */
	for (uint64_t format = 40; format <= 43; format++) {
		test_check(test_texel(format, small[1], small[0], &seen) == 0 && seen.wrong == 0, "two bytes, and others behind them", (unsigned)format);
		test_check(test_texel(format, small[2], small[0], &seen) > 1 && seen.wrong == 1, "one step of a small part", (unsigned)format);
	}
	test_check(test_texel(115, halves[1], halves[0], &seen) <= 1 && seen.worst > 0, "halves near each other, and two that are no numbers", 0);
	test_check(test_texel(115, halves[2], halves[0], &seen) > 1, "halves a hundredth and a half apart", 0);
	test_check(test_texel(115, halves[0], halves[3], &seen) > 100 && seen.open == 0, "no number for one", 0);
	test_check(test_texel(115, halves[3], halves[0], &seen) == 0 && seen.wrong == 0 && seen.open == 1, "one where Apple has no number", 0);
	test_check(test_texel(115, halves[4], halves[0], &seen) > 1 && seen.wrong == 1, "the same, and another part is wrong", 0);
	test_check(test_texel(115, halves[1], halves[0], &seen) <= 1 && seen.open == 0, "no number for no number", 0);
	test_check(test_texel(113, near[1], near[0], &seen) <= 1, "whole numbers one apart", 0);
	test_check(test_texel(113, near[2], near[0], &seen) > 1, "whole numbers two apart", 0);

	memcpy(words[0], (const float[4]){ floats[1], floats[0], floats[2], 0 }, 16);
	memcpy(words[1], (const float[4]){ floats[0], floats[0], floats[3], 0 }, 16);
	compare_words((const uint8_t *)words[0], (const uint8_t *)words[1], 16, &seen);
	test_check(seen.parts == 4 && seen.wrong == 1 && seen.at == 2, "floats in a buffer", seen.at);
	compare_words((const uint8_t *)whole, (const uint8_t *)(whole + 1), 4, &seen);
	test_check(seen.wrong == 1, "five for six", 0);
	compare_words((const uint8_t *)(whole + 2), (const uint8_t *)(whole + 3), 4, &seen);
	test_check(seen.wrong == 1, "two small numbers in a word", 0);
	words[0][0] = 0x5c025800;
	words[1][0] = 0x5c005802;
	compare_words((const uint8_t *)words[0], (const uint8_t *)words[1], 4, &seen);
	test_check(seen.wrong == 0, "two halves in a word", 0);
}

static void
test_show(const char *path)
{
	const struct NmbTextureDescriptor two = { 2, 80, 2, 1, 1, 1, 1, 1, 0, 0 };
	static const uint8_t is[8] = { 1, 2, 3, 0, 4, 5, 6, 0 }, should[8] = { 7, 8, 9, 0, 10, 11, 12, 0 };
	static const uint8_t want[] = "P6\n4 1\n255\n\3\2\1\6\5\4\t\10\7\14\13\n";
	struct compare_case c;

	test_check(compare_show(path, &two, is, should) && compare_open(&c, path), "a picture for people", 0);
	test_check(c.n == sizeof(want) - 1 && memcmp(c.bytes, want, c.n) == 0, "ours on the left, red first", (unsigned)c.n);
	compare_close(&c);
}

/* -- cases for the tool -- */

static FILE *
test_begin(const char *to, const char *name, const char *air, uint32_t stage, const char *module, const char *function)
{
	char path[1024];
	FILE *f;

	snprintf(path, sizeof(path), "%s/%s.case", to, name);
	f = fopen(path, "wb");
	snprintf(path, sizeof(path), "%s/%s.bc", air, module);
	compare_put(f, COMPARE_LIBRARY, stage, 0, path, (uint32_t)strlen(path) + 1, NULL, 0);
	compare_put(f, COMPARE_FUNCTION, stage, 0, function, (uint32_t)strlen(function) + 1, NULL, 0);
	return f;
}

enum test_change { TEST_RIGHT, TEST_ONE_PIXEL, TEST_NO_BLEND, TEST_CHANGES };

/* 16 x 16 pixels, a texel for each, half of its colour and of its alpha over what is there */
static void
test_draw(const char *air, const char *to, const char *name, enum test_change change)
{
	static const float corners[4][4] = { { -1, 1, 0, 0 }, { 1, 1, 1, 0 }, { -1, -1, 0, 1 }, { 1, -1, 1, 1 } }, offset[2], tint[4] = { 0.5f, 0.5f, 0.5f, 0.5f };
	const struct NmbTextureDescriptor t = { 2, 80, TEST_SIDE, TEST_SIDE, 1, 1, 1, 1, 5, 0 };
	const struct NmbSamplerDescriptor sampler = { .min_filter = 1, .mag_filter = 1, .normalized = 1, .max_anisotropy = 1, .lod_max = 1000 };
	const struct compare_draw draw = { 4, 0, 4, 1, { 0 } };
	/* source + destination * (1 - source's alpha); two attributes of two floats out of buffer 0 */
	const struct NmbRenderPipelineDescriptor d = { .colors = { { 80, 15, 1, 1, 5, 0, 1, 5, 0 } }, .samples = 1, .rasterization = 1, .vertex_inputs = 1,
		.attributes = { { 29, 0, 0 }, { 29, 8, 0 } }, .layouts = { { 16, 1, 1 } } };
	uint8_t texels[3][TEST_SIDE * TEST_SIDE * 4];
	char path[1024];
	FILE *f = test_begin(to, name, air, COMPARE_VERTEX, "tint_vs", "mm_tint_vs");

	snprintf(path, sizeof(path), "%s/tint_fs.bc", air);
	compare_put(f, COMPARE_LIBRARY, COMPARE_FRAGMENT, 0, path, (uint32_t)strlen(path) + 1, NULL, 0);
	compare_put(f, COMPARE_FUNCTION, COMPARE_FRAGMENT, 0, "mm_tint_fs", 11, NULL, 0);
	for (uint32_t i = 0; i < TEST_SIDE * TEST_SIDE * 4; i++) {
		texels[0][i] = i % 4 == 3 ? 200 : (uint8_t)(i * 7 % 200);
		texels[1][i] = (uint8_t)(255 - i / 4 % 256);
	}
	for (uint32_t i = 0; i < TEST_SIDE * TEST_SIDE * 4; i++) {
		const float over = change == TEST_NO_BLEND ? 0 : 1 - texels[0][i | 3] / 510.0f;

		texels[2][i] = (uint8_t)lrintf(fminf(texels[0][i] * 0.5f + texels[1][i] * over, 255));
	}
	texels[2][400] ^= change == TEST_ONE_PIXEL ? 0x40 : 0;
	compare_put(f, COMPARE_PIPELINE, 0, 0, &d, sizeof(d), NULL, 0);
	compare_put(f, COMPARE_TARGET, 0, 0, &t, sizeof(t), texels[1], sizeof(texels[1]));
	compare_put(f, COMPARE_BUFFER, COMPARE_VERTEX, 0, corners, sizeof(corners), NULL, 0);
	compare_put(f, COMPARE_BUFFER, COMPARE_VERTEX, 1, offset, sizeof(offset), NULL, 0);
	compare_put(f, COMPARE_BUFFER, COMPARE_FRAGMENT, 0, tint, sizeof(tint), NULL, 0);
	compare_put(f, COMPARE_TEXTURE, COMPARE_FRAGMENT, 0, &t, sizeof(t), texels[0], sizeof(texels[0]));
	compare_put(f, COMPARE_SAMPLER, COMPARE_FRAGMENT, 0, &sampler, sizeof(sampler), NULL, 0);
	compare_put(f, COMPARE_DRAW, 0, 0, &draw, sizeof(draw), NULL, 0);
	compare_put(f, COMPARE_TARGET | COMPARE_AFTER, 0, 0, &t, sizeof(t), texels[2], sizeof(texels[2]));
	fclose(f);
}

/* mm_tg_cs.ll: each thread says what the next one of its group left for it, in two kinds of the group's memory */
static void
test_groups(const char *air, const char *to, const char *name, bool right)
{
	const struct compare_groups groups = { { TEST_GROUPS * TEST_GROUP, 1, 1 }, { TEST_GROUP, 1, 1 } };
	const uint32_t constant = 100, room = 4096, nothing[2 * TEST_GROUPS * TEST_GROUP] = { 0 }, info[2] = { TEST_GROUPS, TEST_GROUP };
	uint32_t out[2 * TEST_GROUPS * TEST_GROUP];
	FILE *f = test_begin(to, name, air, COMPARE_COMPUTE, "tg_cs", "mm_tg_cs");

	for (uint32_t i = 0; i < TEST_GROUPS * TEST_GROUP; i++) {
		const uint32_t next = (i % TEST_GROUP + 1) % TEST_GROUP;

		out[2 * i] = next + (right ? constant : 0);
		out[2 * i + 1] = next + 2000;
	}
	compare_put(f, COMPARE_BUFFER, 0, 0, nothing, sizeof(nothing), NULL, 0);
	compare_put(f, COMPARE_BUFFER, 0, 1, &constant, sizeof(constant), NULL, 0);
	compare_put(f, COMPARE_BUFFER, 0, 2, nothing, 8, NULL, 0);
	compare_put(f, COMPARE_GROUP_MEMORY, 0, 0, &room, sizeof(room), NULL, 0);
	compare_put(f, COMPARE_GROUPS, 0, 0, &groups, sizeof(groups), NULL, 0);
	compare_put(f, COMPARE_BUFFER | COMPARE_AFTER, 0, 0, out, sizeof(out), NULL, 0);
	compare_put(f, COMPARE_BUFFER | COMPARE_AFTER, 0, 2, info, sizeof(info), NULL, 0);
	fclose(f);
}

int
main(int argc, char **argv)
{
	if (argc == 3) {
		test_draw(argv[1], argv[2], "1-right", TEST_RIGHT);
		test_draw(argv[1], argv[2], "2-one-pixel", TEST_ONE_PIXEL);
		test_draw(argv[1], argv[2], "3-no-blend", TEST_NO_BLEND);
		test_groups(argv[1], argv[2], "4-groups", true);
		test_groups(argv[1], argv[2], "5-no-constant", false);
		return 0;
	}
	if (argc != 2) {
		return 2;
	}
	test_file(argv[1]);
	test_places();
	test_far();
	test_show(argv[1]);
	printf("compare-test: %u checks, %u wrong\n", checks, wrong);
	return wrong != 0;
}
