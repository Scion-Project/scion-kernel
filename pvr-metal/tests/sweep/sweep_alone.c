/* SPDX-License-Identifier: MIT-0 */
#include "sweep.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

const char *
sweep_end_name(enum sweep_end end)
{
	static const char *const names[SWEEP_ENDS] = { "made", "refused", "crashed", "slow", "nothing" };

	return names[end];
}

static uint32_t
sweep_ms(const struct timespec *since)
{
	struct timespec now;

	clock_gettime(CLOCK_MONOTONIC, &now);
	return (uint32_t)((now.tv_sec - since->tv_sec) * 1000 + (now.tv_nsec - since->tv_nsec) / 1000000);
}

/* the last line of what it said: an assertion's, mostly */
static void
sweep_last_line(FILE *said, char *why, size_t room)
{
	char line[1024];

	rewind(said);
	while (fgets(line, sizeof(line), said) != NULL) {
		line[strcspn(line, "\n")] = 0;
		if (line[0] != 0) {
			snprintf(why, room, "%s", line);
		}
	}
}

static struct sweep_result *
sweep_shared(void)
{
	void *shared = mmap(NULL, sizeof(struct sweep_result), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANON, -1, 0);

	if (shared == MAP_FAILED) {
		perror("pvr-sweep: mmap");
		exit(2);
	}
	return shared;
}

void
sweep_alone(sweep_work *work, void *with, unsigned seconds, struct sweep_result *result)
{
	static struct sweep_result *shared;
	struct timespec since;
	FILE *said = tmpfile();
	int status = 0;
	pid_t child;

	if (shared == NULL) {
		shared = sweep_shared();
	}
	memset(shared, 0, sizeof(*shared));
	shared->stage = '-';
	clock_gettime(CLOCK_MONOTONIC, &since);
	fflush(NULL);
	if (said == NULL || (child = fork()) < 0) {
		perror("pvr-sweep: a process of its own");
		exit(2);
	}
	if (child == 0) {
		dup2(fileno(said), STDERR_FILENO);
		alarm(seconds);
		work(with, shared);
		_exit(0);
	}
	waitpid(child, &status, 0);
	*result = *shared;
	result->ms = sweep_ms(&since);
	if (WIFSIGNALED(status)) {
		result->end = WTERMSIG(status) == SIGALRM ? SWEEP_SLOW : SWEEP_CRASHED;
		snprintf(result->why, sizeof(result->why), "%s", strsignal(WTERMSIG(status)));
		sweep_last_line(said, result->why, sizeof(result->why));
	} else if (WEXITSTATUS(status) != 0) {
		result->end = SWEEP_CRASHED;
		snprintf(result->why, sizeof(result->why), "it left with %d", WEXITSTATUS(status));
		sweep_last_line(said, result->why, sizeof(result->why));
	}
	fclose(said);
}
