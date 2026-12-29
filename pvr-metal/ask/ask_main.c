/* SPDX-License-Identifier: MIT-0 */
/*
 * pvr-ask [-l] [-c CONSOLE] [-d DEVICE] [-f FIRST] [-m PROGRAM] [-p FOLDER] [-t SECONDS] [-w SECONDS] [-r] [QUESTION...]: ask.h
 * says what for.
 *
 * -l: only the questions, with what follows from each. -c: where each line goes as well, /dev/console for the phone's own GPU. -d: which GPU
 * (the phone's own unless said otherwise). -f: from this number on, to go on behind one that took the phone with it. -m: another pvr-ask that
 * has the model, for a test of this one. -p: pictures that differ go there; without it nothing is written to any disk. -t: for one question.
 * -w: wait for the GPU first, this long at most: while the phone starts, its kernel is not yet that far. -r: those as well that are wrong on purpose.
 *
 * Each question's line is out before it is put: what the last line of a log is about is what the phone did not survive. Behind one that
 * did not end well a small job is tried; only when the GPU does not do that either are the others not asked.
 * The status is 0 when nothing differed and everything came to its end, 3 when the GPU was lost on the way.
 */
#include "ask.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define MAIN_SECONDS    30u     /* the kernel gives a job five */
#define MAIN_ALIVE_S    10u     /* for a small job; more than it takes to start the firmware again */
#define MAIN_ALIVE_N    3u
#define MAIN_LOST       3

static const struct ask_questions *const main_all[] = { &ask_about_numbers, &ask_about_memory, &ask_about_textures, &ask_about_triangles, &ask_about_pixels, &ask_about_samples, &ask_about_time };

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
	bool risky, lost;
	unsigned same, others, ended, left;
};

/* whether the GPU still does anything; the kernel may have to start its firmware again first */
static bool
main_alive(const struct main_asked *m)
{
	const struct ask_put small = { m->program, m->device, ASK_ALIVE, m->seconds < MAIN_ALIVE_S ? m->seconds : MAIN_ALIVE_S, "a small job" };
	struct ask_run run;

	for (unsigned i = 1; i <= MAIN_ALIVE_N; i++) {
		ask_run(&run, &small);
		free(run.answer.bytes);
		if (run.whole) {
			ask_say("   the GPU goes on: a small job was done after it%s\n", i > 1 ? ", not the first time" : "");
			return true;
		}
		ask_say("   a small job after it, try %u of %u: %s\n", i, MAIN_ALIVE_N, run.ended);
		if (run.stuck) {
			return false;
		}
		sleep(1);
	}
	return false;
}

/* tried again and again without a word about why not: the first question says that, if it is still so */
static void
main_wait(const struct main_asked *m, unsigned seconds)
{
	const struct ask_put small = { .program = m->program, .device = m->device, .number = ASK_ALIVE, .seconds = MAIN_ALIVE_S };
	const time_t from = time(NULL);
	struct ask_run run;

	do {
		ask_run(&run, &small);
		free(run.answer.bytes);
		if (run.whole) {
			ask_say("the GPU does small jobs, after %u seconds\n", (unsigned)(time(NULL) - from));
			return;
		}
		sleep(1);
	} while (!run.stuck && time(NULL) - from < (time_t)seconds);
	ask_say("the GPU has done nothing in %u seconds: %s\n", (unsigned)(time(NULL) - from), run.ended);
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
	ask_say("%2u %-10s %s\n", number, q->name, q->asks);
	if ((q->needs & ASK_NO_MODEL) == 0) {
		ask_run(&model, &(struct ask_put){ m->model, "fake", number, 10 * m->seconds, "model" });
	}
	ask_run(&chip, &(struct ask_put){ m->program, m->device, number, m->seconds, "chip" });
	if (chip.whole) {
		ask_compare(q, &chip.answer, model.whole ? &model.answer : NULL, m->pictures, &verdict);
	}
	if ((q->needs & ASK_NO_MODEL) == 0 && !model.whole) {
		ask_say("   (the model itself: %s)\n", model.ended);
	}
	if (!chip.whole) {
		ask_say("   ENDED: %s. If it is wrong: %s\n", chip.ended, q->means);
		m->ended++;
		m->lost = chip.stuck || !main_alive(m);
	} else if (verdict.others != 0) {
		ask_say("   OTHER: %u of %u. What it means: %s\n", verdict.others, verdict.rows, q->means);
		m->others++;
	} else {
		ask_say("   as it should be: %u compared%s, %u ms\n", verdict.rows, verdict.not_compared != 0 ? ", and some the model has no answer to" : "", chip.ms);
		m->same++;
	}
	free(chip.answer.bytes);
	free(model.answer.bytes);
	if (m->lost) {
		ask_say("   THE GPU IS LOST: nothing more is asked. After the phone's next start: pvr-ask -f %u\n", number + 1);
	}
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
	fprintf(stderr, "usage: pvr-ask [-l] [-c CONSOLE] [-d DEVICE] [-f FIRST] [-m PROGRAM] [-p FOLDER] [-t SECONDS] [-w SECONDS] [-r] [QUESTION...]\n");
	return 2;
}

int
main(int argc, char **argv)
{
	struct main_asked m = { .program = argv[0], .model = argv[0], .device = "starbite", .seconds = MAIN_SECONDS, .first = 1 };
	const char *console = NULL;
	unsigned wait = 0;
	int option;

	/* ask_run.c's: a question's number, a device, where the answer goes */
	if (argc == 5 && strcmp(argv[1], "--put") == 0) {
		return ask_child(argv[3], (unsigned)atoi(argv[2]), atoi(argv[4]));
	}
	while ((option = getopt(argc, argv, "lc:d:f:m:p:t:w:r")) != -1) {
		switch (option) {
		case 'l': return main_list();
		case 'c': console = optarg; break;
		case 'd': m.device = optarg; break;
		case 'f': m.first = (unsigned)atoi(optarg); break;
		case 'm': m.model = optarg; break;
		case 'p': m.pictures = optarg; break;
		case 't': m.seconds = (unsigned)atoi(optarg); break;
		case 'w': wait = (unsigned)atoi(optarg); break;
		case 'r': m.risky = true; break;
		default: return main_usage();
		}
	}
	for (int i = optind; i < argc; i++) {
		if (ask_named(argv[i]) == 0) {
			fprintf(stderr, "pvr-ask: there is no question called %s (-l: all of them)\n", argv[i]);
			return 2;
		}
	}
	if (console == NULL && strcmp(m.device, "fake") != 0) {
		console = "/dev/console";
	}
	if (console != NULL && !ask_say_also(console)) {
		ask_say("%s cannot be opened: the lines are only here\n", console);
	}
	if (wait != 0) {
		main_wait(&m, wait);
	}
	for (int i = optind; i < argc && !m.lost; i++) {
		main_put(&m, ask_named(argv[i]));
	}
	for (unsigned i = m.first; optind == argc && !m.lost && ask_numbered(i) != NULL; i++) {
		main_put(&m, i);
	}
	ask_say("asked: %u as they should be, %u other, %u did not end well, %u left out\n", m.same, m.others, m.ended, m.left);
	return m.lost ? MAIN_LOST : m.others + m.ended != 0;
}
