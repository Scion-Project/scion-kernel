/* SPDX-License-Identifier: MIT-0 */
#include "ask.h"

#include "../tests/compare/compare.h"

#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#define COMPARE_SHOWN   4u      /* of the numbers that differ */

/* -- numbers -- */

static bool
compare_same(const struct ask_row *row, uint32_t is, uint32_t should)
{
	float a, b;

	if (is == should || row->kind == ASK_WORDS) {
		return is == should;
	}
	memcpy(&a, &is, 4);
	memcpy(&b, &should, 4);
	if (isnan(a) || isnan(b) || isinf(a) || isinf(b)) {
		return a == b || (isnan(a) && isnan(b));
	}
	return fabsf(a - b) <= (row->near < 0 ? -row->near : row->near * fabsf(b));
}

static void
compare_number(const struct ask_row *row, uint32_t word)
{
	float real;

	memcpy(&real, &word, 4);
	if (row->kind == ASK_WORDS) {
		ask_say("%#" PRIx32, word);
	} else {
		ask_say("%.9g", (double)real);
	}
}

/* how many are something else */
static uint32_t
compare_numbers(const struct ask_row *row, const uint32_t *is, const uint32_t *should, uint32_t n)
{
	uint32_t wrong = 0;

	for (uint32_t i = 0; i < n; i++) {
		wrong += !compare_same(row, is[i], should[i]);
	}
	if (wrong == 0) {
		return 0;
	}
	ask_say("    %s: %u of %u differ:", row->what, wrong, n);
	for (uint32_t i = 0, shown = 0; i < n && shown < COMPARE_SHOWN; i++) {
		if (!compare_same(row, is[i], should[i])) {
			ask_say("%s [%u] ", shown++ != 0 ? "," : "", i);
			compare_number(row, is[i]);
			ask_say(", not ");
			compare_number(row, should[i]);
		}
	}
	ask_say("\n");
	return wrong;
}

/* -- pictures -- */

static uint32_t
compare_picture(const struct ask_question *q, const struct ask_row *row, const struct ask_row *model, const char *folder)
{
	const struct NmbTextureDescriptor *t = (const void *)(row + 1);
	const uint8_t *is = (const uint8_t *)(t + 1), *should = (const uint8_t *)(model + 1) + sizeof(*t);
	struct compare_seen seen;

	compare_texels(t, is, should, &seen);
	if (seen.wrong != 0) {
		ask_say("    %s: %u of %u pixels differ, the furthest at %u, %u: %s, not %s\n", row->what, seen.wrong, seen.parts, (unsigned)(seen.at % t->width),
		    (unsigned)(seen.at / t->width), seen.is, seen.should);
	}
	if (seen.wrong != 0 && folder != NULL) {
		char path[1024], what[sizeof(row->what)];

		snprintf(what, sizeof(what), "%s", row->what);
		for (char *c = strpbrk(what, " /:."); c != NULL; c = strpbrk(c, " /:.")) {
			*c = '-';
		}
		snprintf(path, sizeof(path), "%s/%s-%s.ppm", folder, q->name, what);
		if (compare_show(path, t, is, should)) {
			ask_say("    %s: the chip on the left, the model on the right\n", path);
		}
	}
	return seen.wrong;
}

/* -- */

static const struct ask_row *
compare_find_row(const struct ask_answer *a, const struct ask_row *like)
{
	const struct ask_row *row;
	size_t at = 0;

	while (a != NULL && (row = ask_next(a, &at)) != NULL) {
		if (row->kind == like->kind && row->bytes == like->bytes && strcmp(row->what, like->what) == 0) {
			return row;
		}
	}
	return NULL;
}

static uint32_t
compare_row(const struct ask_question *q, const struct ask_row *row, const struct ask_row *model, const char *folder)
{
	const uint32_t *is = (const void *)(row + 1), n = row->known ? row->bytes / 8 : row->bytes / 4;

	if (row->kind == ASK_PICTURE) {
		return compare_picture(q, row, model, folder);
	}
	return compare_numbers(row, is, row->known ? is + n : (const uint32_t *)(model + 1), n);
}

void
ask_compare(const struct ask_question *q, const struct ask_answer *chip, const struct ask_answer *model, const char *pictures, struct ask_verdict *verdict)
{
	const struct ask_row *row;
	size_t at = 0;

	*verdict = (struct ask_verdict){ 0 };
	while ((row = ask_next(chip, &at)) != NULL) {
		const struct ask_row *same = row->known ? row : compare_find_row(model, row);

		if (row->kind == ASK_SAYS) {
			ask_say("    %s\n", (const char *)(row + 1));
		} else if (same == NULL) {
			verdict->not_compared++;
		} else {
			verdict->rows++;
			verdict->others += compare_row(q, row, same, pictures) != 0;
		}
	}
}
