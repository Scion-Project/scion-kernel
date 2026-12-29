/* SPDX-License-Identifier: MIT-0 */
/*
 * pvr-ask: what is only the chip's to say, asked one question after the other.
 *
 * The driver above the kernel (pvr-metal) has only ever met a core in software (tests/core, compiler/sim). Between the kernel's
 * own steps (docs/pixel10-gpu.md) and a compositor that draws with it, this program puts the open questions to the real one:
 * small shaders and pictures of our own, each done by the chip and by the model, and a line that says whether the two agree. Where they
 * do not, or the model cannot know, the line has what the chip said and what follows from it.
 *
 * Each question runs in a process of its own with a connection of its own, twice: once on the model, once on the chip. A fault, a
 * hang or a crash ends that question and no other.
 */
#ifndef PVR_ASK_H
#define PVR_ASK_H

#include "NativeMetalObjects.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* -- answers: rows, each with a name, written by the process that asks and read by the one that compares -- */

enum ask_kind {
	ASK_FLOATS = 1,         /* `near`: how far off one may be, as a part of itself; below 0: as a number */
	ASK_WORDS,              /* the same bits */
	ASK_PICTURE,            /* struct NmbTextureDescriptor, then the texels of its first level: compare_look.c says what is near */
	ASK_SAYS,               /* text for people, compared with nothing: times, counts */
};

struct ask_row {
	uint32_t kind, bytes;           /* those behind this */
	float near;
	/* the numbers there should be are behind those there are, and no model is needed for this row */
	uint32_t known;
	char what[48];
};

struct ask_answer {
	uint8_t *bytes;
	size_t n, room;
};

void ask_floats(struct ask_answer *a, const char *what, float near, const float *is, uint32_t n);
void ask_floats_known(struct ask_answer *a, const char *what, float near, const float *is, const float *should, uint32_t n);
void ask_words(struct ask_answer *a, const char *what, const uint32_t *is, uint32_t n);
void ask_words_known(struct ask_answer *a, const char *what, const uint32_t *is, const uint32_t *should, uint32_t n);
void ask_picture(struct ask_answer *a, const char *what, const struct NmbTextureDescriptor *t, const void *texels);
void ask_says(struct ask_answer *a, const char *text, ...) __attribute__((format(printf, 2, 3)));
/* the row at `*at`, and `*at` behind it; NULL: no more, or not a whole one */
const struct ask_row *ask_next(const struct ask_answer *a, size_t *at);

/* -- the GPU a question is put to -- */

struct ask_gpu {
	struct NmbDevice *device;
	struct NmbLibrary *library;
	struct NmbQueue *queue;
	const char *name;               /* what ask_connect() was given */
	bool model;                     /* the core in software: slow, so it is asked for less where only the time or a cache is in question */
};

/* `device`: a name of mmd_device_open(); "fake" is the model, a core of its own each time */
bool ask_connect(struct ask_gpu *gpu, const char *device);

/* The jobs sent, and waited for. false: they failed or did not end, which is said on stderr */
bool ask_done(struct NmbCommandBuffer *commands);
void *ask_bytes_of(struct NmbBuffer *buffer);

/* -- questions -- */

enum ask_needs {
	ASK_NO_MODEL = 1,       /* the model stops at this: what the chip says is all there is */
	ASK_RISKY = 2,          /* it is meant to hang or to fault: only with -r */
	ASK_MSAA = 4,           /* MM_MSAA=1 */
};

struct ask_question {
	const char *name;       /* what to call it on the command line */
	const char *asks;       /* the question, in words */
	const char *means;      /* what follows when the chip says something else */
	bool (*put)(struct ask_gpu *gpu, struct ask_answer *a);
	unsigned needs;         /* enum ask_needs */
};

struct ask_questions {
	const struct ask_question *questions;
	unsigned n;
};

/* in the order to ask them: what the next ones build on first, what can hang last */
extern const struct ask_questions ask_about_numbers, ask_about_memory, ask_about_textures, ask_about_triangles, ask_about_pixels, ask_about_samples, ask_about_time;
/* by the number a line has, from 1 on; NULL: no more */
const struct ask_question *ask_numbered(unsigned number);
/* 0: there is none called so */
unsigned ask_named(const char *name);

/* -- said -- */

/* as printf(); it goes out line by line, a line at once when it is whole */
void ask_say(const char *text, ...) __attribute__((format(printf, 1, 2)));
/* the same lines there too, each with the program's name before it. false: it cannot be opened */
bool ask_say_also(const char *console);

/* -- in a process of its own -- */

struct ask_put {
	const char *program;    /* this one, by a path that starts it */
	const char *device;     /* as for ask_connect() */
	unsigned number;        /* the question's; ASK_ALIVE: only whether a small job is done */
	unsigned seconds;       /* and then it is killed */
	const char *who;        /* before each line that process says on its own; NULL: they are not said */
};
#define ASK_ALIVE       0u

struct ask_run {
	struct ask_answer answer;
	bool whole;             /* it came to its end */
	bool stuck;             /* killed, and still there */
	unsigned ms;
	char ended[96];         /* how, when it did not */
};

void ask_run(struct ask_run *run, const struct ask_put *put);
/* that process: puts its question, writes the answer to `to`. The status to leave with */
int ask_child(const char *device, unsigned number, int to);
/* a small kernel of stores does what it should; `seed`: another one each time */
bool ask_stores(struct ask_gpu *gpu, uint32_t seed);

/* -- compared -- */

struct ask_verdict {
	unsigned rows, others;          /* rows with something to compare; those that differ */
	unsigned not_compared;          /* rows the model has no answer to */
};

/* a line for each row that differs, or that only the chip has an answer to; pictures into the folder `pictures`, or NULL */
void ask_compare(const struct ask_question *q, const struct ask_answer *chip, const struct ask_answer *model, const char *pictures, struct ask_verdict *verdict);

#endif /* PVR_ASK_H */
