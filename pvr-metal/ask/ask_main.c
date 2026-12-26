/* SPDX-License-Identifier: MIT-0 */
/*
 * pvr-ask [-l] [-d DEVICE] [-f FIRST] [-m PROGRAM] [-p FOLDER] [-t SECONDS] [-r] [QUESTION...]: ask.h says what for.
 *
 * -l: only the questions, with what follows from each. -d: which GPU (the phone's own unless said otherwise). -f: from this number on, to go on
 * behind one that took the phone with it. -m: another pvr-ask that has the model, for a test of this one. -p: pictures that differ go there. -t: for
 * one question. -r: those as well that are wrong on purpose.
 *
 * Each question's line is on the disk before it is put: what the last line of a log is about is what the phone did not survive.
 * The status is 0 when nothing differed and everything came to its end.
 */
#include "ask.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define MAIN_SECONDS    60u

static const struct ask_questions *const main_all[] = { &ask_about_numbers, &ask_about_memory, &ask_about_textures, &ask_about_triangles, &ask_about_pixels, &ask_about_time };

const struct ask_question *
ask_numbered(unsigned number)
{
	for (unsigned i = 0; i < sizeof(main_all) / sizeof(main_all[0]); i++) {
		if (number >= 1 && number <= main_all[i]->n) {
			return &main_all[i]->questions[number - 1];
		}
		number -= main_all[i]->n;
	}
	return NULL;
}

unsigned
ask_named(const char *name)
{
	const struct ask_question *q;

	for (unsigned i = 1; (q = ask_numbered(i)) != NULL; i++) {
		if (strcmp(q->name, name) == 0) {
			return i;
		}
	}
	return 0;
}

struct main_asked {
	const char *program, *model, *device, *pictures;
	unsigned seconds, first;
	bool risky;
	unsigned same, others, ended, left;
};

static void
main_written(void)
{
	fflush(stdout);
	/* a pipe or a terminal has no disk */
	(void)fsync(STDOUT_FILENO);
}

static void
main_put(struct main_asked *m, unsigned number)
{
	const struct ask_question *q = ask_numbered(number);
	struct ask_run chip, model = { 0 };
	struct ask_verdict verdict = { 0 };

	if (((q->needs & ASK_RISKY) != 0 && !m->risky) || ((q->needs & ASK_NO_MODEL) != 0 && strcmp(m->device, "fake") == 0)) {
		m->left++;
		return;
	}
	printf("%2u %-10s %s\n", number, q->name, q->asks);
	main_written();
	if ((q->needs & ASK_NO_MODEL) == 0) {
		ask_run(&model, m->model, "fake", number, 10 * m->seconds);
	}
	ask_run(&chip, m->program, m->device, number, m->seconds);
	if (chip.whole) {
		ask_compare(q, &chip.answer, model.whole ? &model.answer : NULL, m->pictures, &verdict);
	}
	if (!chip.whole) {
		printf("   ENDED: %s. If it is wrong: %s\n", chip.ended, q->means);
		m->ended++;
	} else if (verdict.others != 0) {
		printf("   OTHER: %u of %u. What it means: %s\n", verdict.others, verdict.rows, q->means);
		m->others++;
	} else {
		printf("   as it should be: %u compared%s, %u ms\n", verdict.rows, verdict.not_compared != 0 ? ", and some the model has no answer to" : "", chip.ms);
		m->same++;
	}
	if ((q->needs & ASK_NO_MODEL) == 0 && !model.whole) {
		printf("   (the model itself: %s)\n", model.ended);
	}
	free(chip.answer.bytes);
	free(model.answer.bytes);
	main_written();
}

static int
main_list(void)
{
	const struct ask_question *q;

	for (unsigned i = 1; (q = ask_numbered(i)) != NULL; i++) {
		printf("%2u %-10s %s\n              if not: %s\n", i, q->name, q->asks, q->means);
	}
	return 0;
}

static int
main_usage(void)
{
	fprintf(stderr, "usage: pvr-ask [-l] [-d DEVICE] [-f FIRST] [-m PROGRAM] [-p FOLDER] [-t SECONDS] [-r] [QUESTION...]\n");
	return 2;
}

int
main(int argc, char **argv)
{
	struct main_asked m = { .program = argv[0], .model = argv[0], .device = "starbite", .seconds = MAIN_SECONDS, .first = 1 };
	int option;

	/* ask_run.c's: a question's number, a device, where the answer goes */
	if (argc == 5 && strcmp(argv[1], "--put") == 0) {
		return ask_child(argv[3], (unsigned)atoi(argv[2]), atoi(argv[4]));
	}
	while ((option = getopt(argc, argv, "ld:f:m:p:t:r")) != -1) {
		switch (option) {
		case 'l': return main_list();
		case 'd': m.device = optarg; break;
		case 'f': m.first = (unsigned)atoi(optarg); break;
		case 'm': m.model = optarg; break;
		case 'p': m.pictures = optarg; break;
		case 't': m.seconds = (unsigned)atoi(optarg); break;
		case 'r': m.risky = true; break;
		default: return main_usage();
		}
	}
	for (int i = optind; i < argc; i++) {
		if (ask_named(argv[i]) == 0) {
			fprintf(stderr, "pvr-ask: there is no question called %s (-l: all of them)\n", argv[i]);
			return 2;
		}
		main_put(&m, ask_named(argv[i]));
	}
	for (unsigned i = m.first; optind == argc && ask_numbered(i) != NULL; i++) {
		main_put(&m, i);
	}
	printf("asked: %u as they should be, %u other, %u did not end well, %u left out\n", m.same, m.others, m.ended, m.left);
	return m.others + m.ended != 0;
}
