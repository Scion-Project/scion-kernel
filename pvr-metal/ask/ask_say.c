/* SPDX-License-Identifier: MIT-0 */
/*
 * What pvr-ask says: whole lines, to stdout and, on the phone, to the console, which is the log a computer reads over the USB cable.
 * A line is out before the next step is taken: when the phone hangs, everything up to that step has been said.
 */
#include "ask.h"

#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define SAY_LINE        1000u
#define SAY_TRIES       200u    /* of 10 ms: a console nobody takes anything from must not stop the questions */

static char say_line[SAY_LINE];
static size_t say_n;
static int say_console = -1;

bool
ask_say_also(const char *console)
{
	say_console = open(console, O_WRONLY | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
	return say_console >= 0;
}

static void
say_out(int to, const char *text, size_t n)
{
	unsigned tries = 0;

	while (n != 0 && tries < SAY_TRIES) {
		const ssize_t done = write(to, text, n);

		if (done > 0) {
			text += done;
			n -= (size_t)done;
		} else if (done < 0 && errno != EAGAIN && errno != EINTR) {
			return;
		} else {
			tries++;
			usleep(10000);
		}
	}
}

static void
say_whole_line(void)
{
	static const char name[] = "pvr-ask: ";
	char named[sizeof(name) + SAY_LINE];

	say_out(STDOUT_FILENO, say_line, say_n);
	/* a pipe or a terminal has no disk */
	(void)fsync(STDOUT_FILENO);
	if (say_console >= 0) {
		/* in one piece, so that no word of the kernel's gets into it */
		memcpy(named, name, sizeof(name) - 1);
		memcpy(named + sizeof(name) - 1, say_line, say_n);
		say_out(say_console, named, sizeof(name) - 1 + say_n);
	}
	say_n = 0;
}

void
ask_say(const char *text, ...)
{
	char said[SAY_LINE];
	va_list with;

	va_start(with, text);
	vsnprintf(said, sizeof(said), text, with);
	va_end(with);
	for (const char *c = said; *c != 0; c++) {
		say_line[say_n++] = *c;
		if (*c != '\n' && say_n == sizeof(say_line) - 1) {
			say_line[say_n++] = '\n';
		}
		if (say_line[say_n - 1] == '\n') {
			say_whole_line();
		}
	}
}
