/* SPDX-License-Identifier: MIT-0 */
#include "ask.h"

#include "compare_case.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* `more` is behind `bytes` */
static void
answer_put(struct ask_answer *a, struct ask_row row, const char *what, const void *bytes, uint32_t n, const void *more, uint32_t more_n)
{
	const size_t all = sizeof(row) + ((n + more_n + 7u) & ~7u);
	const struct ask_row *other;
	size_t at = 0;

	while (row.kind != ASK_SAYS && (other = ask_next(a, &at)) != NULL) {
		if (strncmp(other->what, what, sizeof(other->what) - 1) == 0) {
			fprintf(stderr, "pvr-ask: two rows called %s\n", what);
			exit(1);
		}
	}
	if (a->n + all > a->room) {
		a->room = 2 * a->room + all;
		a->bytes = realloc(a->bytes, a->room);
		if (a->bytes == NULL) {
			fprintf(stderr, "pvr-ask: no memory for an answer\n");
			exit(1);
		}
	}
	row.bytes = n + more_n;
	snprintf(row.what, sizeof(row.what), "%s", what);
	memset(a->bytes + a->n, 0, all);
	memcpy(a->bytes + a->n, &row, sizeof(row));
	memcpy(a->bytes + a->n + sizeof(row), bytes, n);
	if (more_n != 0) {
		memcpy(a->bytes + a->n + sizeof(row) + n, more, more_n);
	}
	a->n += all;
}

void
ask_floats(struct ask_answer *a, const char *what, float near, const float *is, uint32_t n)
{
	answer_put(a, (struct ask_row){ .kind = ASK_FLOATS, .near = near }, what, is, 4 * n, NULL, 0);
}

void
ask_floats_known(struct ask_answer *a, const char *what, float near, const float *is, const float *should, uint32_t n)
{
	answer_put(a, (struct ask_row){ .kind = ASK_FLOATS, .near = near, .known = 1 }, what, is, 4 * n, should, 4 * n);
}

void
ask_words(struct ask_answer *a, const char *what, const uint32_t *is, uint32_t n)
{
	answer_put(a, (struct ask_row){ .kind = ASK_WORDS }, what, is, 4 * n, NULL, 0);
}

void
ask_words_known(struct ask_answer *a, const char *what, const uint32_t *is, const uint32_t *should, uint32_t n)
{
	answer_put(a, (struct ask_row){ .kind = ASK_WORDS, .known = 1 }, what, is, 4 * n, should, 4 * n);
}

void
ask_picture(struct ask_answer *a, const char *what, const struct NmbTextureDescriptor *t, const void *texels)
{
	answer_put(a, (struct ask_row){ .kind = ASK_PICTURE }, what, t, sizeof(*t), texels, (uint32_t)compare_place(t, compare_layers(t), 0));
}

void
ask_says(struct ask_answer *a, const char *text, ...)
{
	char said[256];
	va_list with;

	va_start(with, text);
	vsnprintf(said, sizeof(said), text, with);
	va_end(with);
	answer_put(a, (struct ask_row){ .kind = ASK_SAYS }, "", said, (uint32_t)strlen(said) + 1, NULL, 0);
}

const struct ask_row *
ask_next(const struct ask_answer *a, size_t *at)
{
	const struct ask_row *row = (const void *)(a->bytes + *at);

	if (*at + sizeof(*row) > a->n || a->n - *at - sizeof(*row) < ((row->bytes + 7u) & ~7u)) {
		return NULL;
	}
	*at += sizeof(*row) + ((row->bytes + 7u) & ~7u);
	return row;
}
