/* SPDX-License-Identifier: MIT-0 */
#include "ask.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define RUN_GONE_MS     10000u  /* for a process that is over to go: the kernel takes its connection down first */
#define RUN_LINES       40u     /* of what one process says */

extern char **environ;

static unsigned
run_ms(const struct timespec *since)
{
	struct timespec now;

	clock_gettime(CLOCK_MONOTONIC, &now);
	return (unsigned)((now.tv_sec - since->tv_sec) * 1000 + (now.tv_nsec - since->tv_nsec) / 1000000);
}

/* a new program and not a copy of this one: nothing of a connection to the kernel is taken along */
static pid_t
run_start(const struct ask_put *put, int answers, int words)
{
	char at[16], descriptor[16];
	char *const arguments[] = { (char *)put->program, (char *)"--put", at, (char *)put->device, descriptor, NULL };
	posix_spawn_file_actions_t files;
	pid_t child;
	int error;

	snprintf(at, sizeof(at), "%u", put->number);
	snprintf(descriptor, sizeof(descriptor), "%d", answers);
	posix_spawn_file_actions_init(&files);
	posix_spawn_file_actions_adddup2(&files, words, STDERR_FILENO);
	posix_spawn_file_actions_addclose(&files, words);
	error = posix_spawnp(&child, put->program, &files, NULL, arguments, environ);
	posix_spawn_file_actions_destroy(&files);
	if (error != 0) {
		ask_say("   %s does not start: %s\n", put->program, strerror(error));
		return -1;
	}
	return child;
}

/* -- what it writes -- */

struct run_words {
	char line[300];
	size_t n;
	unsigned lines;
};

/* the driver's own words, as they come: they are the last thing there is when the phone hangs */
static void
run_say(struct run_words *w, const char *who, const char *text, size_t n)
{
	for (size_t i = 0; who != NULL && i < n; i++) {
		if (text[i] != '\n') {
			w->line[w->n++] = text[i];
		}
		if (text[i] == '\n' || w->n == sizeof(w->line) - 1) {
			w->line[w->n] = 0;
			if (w->lines < RUN_LINES && w->n != 0) {
				ask_say("    %s: %s\n", who, w->line);
			} else if (w->lines == RUN_LINES) {
				ask_say("    %s: more, which is left out\n", who);
			}
			w->lines += w->n != 0;
			w->n = 0;
		}
	}
}

/* false: closed */
static bool
run_take(struct ask_answer *a, int from)
{
	ssize_t n;

	if (a->room - a->n < 65536) {
		a->room = 2 * a->room + 65536;
		a->bytes = realloc(a->bytes, a->room);
		if (a->bytes == NULL) {
			abort();
		}
	}
	n = read(from, a->bytes + a->n, a->room - a->n);
	a->n += n > 0 ? (size_t)n : 0;
	return n > 0 || (n < 0 && errno == EINTR);
}

/* the answer and the words, until both are closed or the time is over. false: it is over */
static bool
run_read(struct ask_answer *a, const struct ask_put *put, int answers, int words, const struct timespec *since)
{
	struct pollfd ready[2] = { { .fd = answers, .events = POLLIN }, { .fd = words, .events = POLLIN } };
	struct run_words w = { .n = 0 };
	char text[512];

	while (ready[0].fd >= 0 || ready[1].fd >= 0) {
		const unsigned ms = run_ms(since);

		if (ms >= 1000 * put->seconds || poll(ready, 2, (int)(1000 * put->seconds - ms)) == 0) {
			return false;
		}
		if (ready[0].revents != 0 && !run_take(a, answers)) {
			ready[0].fd = -1;
		}
		if (ready[1].revents != 0) {
			const ssize_t n = read(words, text, sizeof(text));

			if (n > 0) {
				run_say(&w, put->who, text, (size_t)n);
			} else if (n == 0 || errno != EINTR) {
				ready[1].fd = -1;
			}
		}
	}
	run_say(&w, put->who, "\n", 1);
	return true;
}

/* -- its end -- */

/* false: it does not go, not even killed: something in the kernel holds it, and who waits for it waits for ever */
static bool
run_gone(pid_t child, int *status)
{
	struct timespec since;

	clock_gettime(CLOCK_MONOTONIC, &since);
	while (waitpid(child, status, WNOHANG) == 0) {
		if (run_ms(&since) > RUN_GONE_MS) {
			return false;
		}
		usleep(2000);
	}
	return true;
}

static void
run_ended(struct ask_run *run, pid_t child, bool in_time, unsigned seconds)
{
	int status = 0;

	if (!in_time) {
		kill(child, SIGKILL);
	}
	run->stuck = !run_gone(child, &status);
	run->whole = in_time && !run->stuck && WIFEXITED(status) && WEXITSTATUS(status) == 0;
	if (run->stuck) {
		snprintf(run->ended, sizeof(run->ended), "%s, and the kernel does not let go of its process", in_time ? "it answered" : "it hung");
	} else if (!in_time) {
		snprintf(run->ended, sizeof(run->ended), "nothing after %u seconds", seconds);
	} else if (WIFSIGNALED(status)) {
		snprintf(run->ended, sizeof(run->ended), "%s", strsignal(WTERMSIG(status)));
	} else {
		snprintf(run->ended, sizeof(run->ended), "%s", run->whole ? "" : "it gave up");
	}
}

void
ask_run(struct ask_run *run, const struct ask_put *put)
{
	struct timespec since;
	int answers[2], words[2];
	pid_t child;

	*run = (struct ask_run){ .ended = "it could not be started" };
	clock_gettime(CLOCK_MONOTONIC, &since);
	if (pipe(answers) != 0) {
		return;
	}
	if (pipe(words) != 0) {
		close(answers[0]);
		close(answers[1]);
		return;
	}
	fcntl(answers[0], F_SETFD, FD_CLOEXEC);
	fcntl(words[0], F_SETFD, FD_CLOEXEC);
	child = run_start(put, answers[1], words[1]);
	close(answers[1]);
	close(words[1]);
	if (child > 0) {
		run_ended(run, child, run_read(&run->answer, put, answers[0], words[0], &since), put->seconds);
	}
	close(answers[0]);
	close(words[0]);
	run->ms = run_ms(&since);
}
