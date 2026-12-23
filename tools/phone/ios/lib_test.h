/* SPDX-License-Identifier: MIT-0 */
/* lib_test.h: a made-up scion-phoned for the tests of its library on a Mac (tools/phone-ios-test.sh) */
#import <Foundation/Foundation.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include "phone_ios.h"

static unsigned checks;
#define CHECK(x) do { checks++; if (!(x)) { fprintf(stderr, "%s: line %d: %s\n", getprogname(), __LINE__, #x); exit(1); } } while (0)

static int door = -1, client = -1;

/* time for the library, its timers and its queues */
static void
turn(double s)
{
	[NSRunLoop.mainRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:s]];
}

static void
open_door(void)
{
	struct sockaddr_un at = { .sun_family = AF_UNIX, .sun_path = PHONE_SOCKET };

	unlink(PHONE_SOCKET);
	door = socket(AF_UNIX, SOCK_STREAM, 0);
	CHECK(bind(door, (struct sockaddr *)&at, sizeof(at)) == 0 && listen(door, 4) == 0);
}

static NSString *
heard(void)
{
	char text[4096];
	struct pollfd p = { .fd = client, .events = POLLIN };
	ssize_t n = 0;

	turn(0.15);
	if (poll(&p, 1, 0) > 0) {
		n = recv(client, text, sizeof(text) - 1, 0);
	}
	text[n > 0 ? n : 0] = 0;
	return @(text);
}

static void
let_in(double most)
{
	struct pollfd p = { .fd = door, .events = POLLIN };

	for (double t = 0; t < most && poll(&p, 1, 0) == 0; t += 0.1) {
		turn(0.1);
	}
	CHECK(poll(&p, 1, 0) == 1);
	client = accept(door, NULL, NULL);
}

static void
say(const char *text)
{
	CHECK(send(client, text, strlen(text), 0) == (ssize_t)strlen(text));
	turn(0.15);
}
