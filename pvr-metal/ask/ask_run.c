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
run_start(const char *program, const char *device, unsigned number, int to)
{
	char at[16], descriptor[16];
	char *const arguments[] = { (char *)program, (char *)"--put", at, (char *)device, descriptor, NULL };
	pid_t child;
	int error;

	snprintf(at, sizeof(at), "%u", number);
	snprintf(descriptor, sizeof(descriptor), "%d", to);
	fflush(NULL);
	error = posix_spawnp(&child, program, NULL, NULL, arguments, environ);
	if (error != 0) {
		fprintf(stderr, "pvr-ask: %s does not start: %s\n", program, strerror(error));
		return -1;
	}
	return child;
}

/* all that is written, until the other side is closed or the time is over. false: it is over */
static bool
run_read(struct ask_answer *a, int from, const struct timespec *since, unsigned seconds)
{
	for (;;) {
		const unsigned ms = run_ms(since);
		struct pollfd ready = { .fd = from, .events = POLLIN };
		ssize_t n;

		if (ms >= 1000 * seconds || poll(&ready, 1, (int)(1000 * seconds - ms)) == 0) {
			return false;
		}
		if (a->room - a->n < 65536) {
			a->room = 2 * a->room + 65536;
			a->bytes = realloc(a->bytes, a->room);
			if (a->bytes == NULL) {
				return false;
			}
		}
		n = read(from, a->bytes + a->n, a->room - a->n);
		if (n == 0 || (n < 0 && errno != EINTR)) {
			return true;
		}
		a->n += n > 0 ? (size_t)n : 0;
	}
}

void
ask_run(struct ask_run *run, const char *program, const char *device, unsigned number, unsigned seconds)
{
	struct timespec since;
	int pipes[2], status = 0;
	pid_t child;
	bool in_time;

	*run = (struct ask_run){ .ended = "it could not be started" };
	clock_gettime(CLOCK_MONOTONIC, &since);
	if (pipe(pipes) != 0) {
		return;
	}
	fcntl(pipes[0], F_SETFD, FD_CLOEXEC);
	child = run_start(program, device, number, pipes[1]);
	close(pipes[1]);
	if (child > 0) {
		in_time = run_read(&run->answer, pipes[0], &since, seconds);
		if (!in_time) {
			kill(child, SIGKILL);
		}
		waitpid(child, &status, 0);
		run->whole = WIFEXITED(status) && WEXITSTATUS(status) == 0;
		if (!in_time) {
			snprintf(run->ended, sizeof(run->ended), "nothing after %u seconds", seconds);
		} else if (WIFSIGNALED(status)) {
			snprintf(run->ended, sizeof(run->ended), "%s", strsignal(WTERMSIG(status)));
		} else {
			snprintf(run->ended, sizeof(run->ended), "%s", run->whole ? "" : "it gave up");
		}
	}
	close(pipes[0]);
	run->ms = run_ms(&since);
}
