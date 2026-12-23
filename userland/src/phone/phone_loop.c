/* SPDX-License-Identifier: MIT-0 */
/* phone_loop.c: see phone_loop.h */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#include "phone_loop.h"

static bool
unblock(int fd)
{
	int flags = fcntl(fd, F_GETFL);

	return flags >= 0 && fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0 && fcntl(fd, F_SETFD, FD_CLOEXEC) == 0;
}

void
phone_loop_init(struct phone_loop *l, struct phone_service *service, const struct phone_backend *back, void *b, int modem, int door)
{
	memset(l, 0, sizeof(*l));
	l->service = service;
	l->back = back;
	l->b = b;
	l->modem = modem;
	l->door = door;
	l->wake = -1;
	l->busy_ms = 100;
	l->idle_ms = 1000;
	(void)unblock(modem);
	for (uint32_t i = 0; i < PHONE_CLIENTS; i++) {
		l->client[i].fd = -1;
	}
}

int
phone_loop_door(const char *path)
{
	struct sockaddr_un at = { .sun_family = AF_UNIX };
	int fd;

	if (strlen(path) >= sizeof(at.sun_path)) {
		errno = ENAMETOOLONG;
		return -1;
	}
	strcpy(at.sun_path, path);
	if ((fd = socket(AF_UNIX, SOCK_STREAM, 0)) < 0) {
		return -1;
	}
	(void)unlink(path);
	if (!unblock(fd) || bind(fd, (struct sockaddr *)&at, sizeof(at)) != 0 || chmod(path, 0666) != 0 || listen(fd, 8) != 0) {
		int e = errno;

		close(fd);
		errno = e;
		return -1;
	}
	return fd;
}

bool
phone_loop_write(struct phone_loop *l, const uint8_t *message, uint32_t n)
{
	return write(l->modem, message, n) == (ssize_t)n;
}

/* ---- the programs ---- */

/* memory that held a number or a text is not left as it was */
static void
wipe(char *p, uint32_t n)
{
	volatile char *v = p;

	while (n-- != 0) {
		*v++ = 0;
	}
}

static void
push(struct phone_loop_client *c)
{
	ssize_t n;
	uint32_t at = 0;

	while (at < c->out_n && (n = send(c->fd, c->out + at, c->out_n - at, 0)) > 0) {
		at += (uint32_t)n;
	}
	if (at < c->out_n && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
		c->dead = true;
	}
	memmove(c->out, c->out + at, c->out_n - at);
	wipe(c->out + c->out_n - at, at);
	c->out_n -= at;
}

void
phone_loop_line(struct phone_loop *l, uint32_t client, const char *line)
{
	struct phone_loop_client *c = &l->client[client];
	uint32_t n = (uint32_t)strlen(line);

	if (c->fd < 0 || c->dead) {
		return;
	}
	if (c->out_n + n + 1 > c->out_room) {
		uint32_t room = c->out_n + n + 4096;
		char *more = room <= PHONE_OUT ? malloc(room) : NULL;

		if (more == NULL) {             /* it does not read. What it was not told it is told when it comes again */
			c->dead = true;
			return;
		}
		if (c->out_n != 0) {
			memcpy(more, c->out, c->out_n);
			wipe(c->out, c->out_n);
		}
		free(c->out);
		c->out = more;
		c->out_room = room;
	}
	memcpy(c->out + c->out_n, line, n);
	c->out[c->out_n + n] = '\n';
	c->out_n += n + 1;
	push(c);
}

static void
let_in(struct phone_loop *l)
{
	int fd;

	while ((fd = accept(l->door, NULL, NULL)) >= 0) {
		uint8_t may = l->may(fd);
		uint32_t i = 0;

		while (i < PHONE_CLIENTS && l->client[i].fd >= 0) {
			i++;
		}
		if (may == 0 || i == PHONE_CLIENTS || !unblock(fd)) {
			close(fd);
			continue;
		}
#ifdef SO_NOSIGPIPE
		(void)setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &(int){ 1 }, sizeof(int));
#endif
		l->client[i].fd = fd;
		phone_service_client(l->service, i, may);
	}
}

static void
hear(struct phone_loop *l, uint32_t i)
{
	struct phone_loop_client *c = &l->client[i];
	ssize_t n;
	char *end;

	/* (a line longer than any may be: no room is left, recv() says 0, and that is the end of the program that said it) */
	n = recv(c->fd, c->in + c->in_n, sizeof(c->in) - c->in_n, 0);
	if (n <= 0) {
		c->dead = c->dead || n == 0 || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR);
		return;
	}
	c->in_n += (uint32_t)n;
	while (!c->dead && (end = memchr(c->in, '\n', c->in_n)) != NULL) {
		uint32_t used = (uint32_t)(end - c->in) + 1;

		*end = 0;
		phone_service_line(l->service, i, c->in, l->now());
		memmove(c->in, c->in + used, c->in_n - used);
		wipe(c->in + c->in_n - used, used);
		c->in_n -= used;
	}
}

static void
throw_out(struct phone_loop *l)
{
	for (uint32_t i = 0; i < PHONE_CLIENTS; i++) {
		struct phone_loop_client *c = &l->client[i];

		if (c->fd >= 0 && c->dead) {
			phone_service_gone(l->service, i, l->now());
			close(c->fd);
			wipe(c->in, c->in_n);
			if (c->out_n != 0) {
				wipe(c->out, c->out_n);
			}
			free(c->out);
			*c = (struct phone_loop_client){ .fd = -1 };
		}
	}
}

/* ---- the modem ---- */

static bool
hear_modem(struct phone_loop *l)
{
	uint8_t m[PHONE_MESSAGE];
	ssize_t n;

	for (unsigned i = 0; i < 64; i++) {             /* (the programs are to have their turn too) */
		if ((n = read(l->modem, m, sizeof(m))) <= 0) {
			return n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR);
		}
		if (n == 8 && m[0] == 0xff) {
			if (l->here) {                  /* also when it says "here" twice: it started over in between */
				l->back->modem(l->b, false, l->now());
			}
			l->here = m[1] == 1;
			if (l->here) {
				l->back->modem(l->b, true, l->now());
			}
		} else if (l->here) {
			l->back->heard(l->b, m, (uint32_t)n, l->now());
		}
		memset(m, 0, sizeof(m));
	}
	return true;
}

bool
phone_loop_once(struct phone_loop *l)
{
	struct pollfd p[3 + PHONE_CLIENTS];
	uint32_t who[3 + PHONE_CLIENTS], n = 0;
	bool busy = l->back->state(l->b)->power == PHONE_STARTING || l->back->call(l->b, 0) != NULL;
	bool there = true;

	p[n++] = (struct pollfd){ .fd = l->modem, .events = POLLIN };
	p[n++] = (struct pollfd){ .fd = l->door, .events = POLLIN };
	p[n++] = (struct pollfd){ .fd = l->wake, .events = POLLIN };
	for (uint32_t i = 0; i < PHONE_CLIENTS; i++) {
		if (l->client[i].fd >= 0) {
			who[n] = i;
			p[n++] = (struct pollfd){ .fd = l->client[i].fd, .events = (short)(POLLIN | (l->client[i].out_n != 0 ? POLLOUT : 0)) };
		}
	}
	if (poll(p, n, l->here && busy ? l->busy_ms : l->idle_ms) > 0) {
		char c[16];

		if (p[0].revents != 0) {
			there = hear_modem(l);
		}
		if ((p[2].revents & POLLIN) != 0 && read(l->wake, c, sizeof(c)) > 0) {
			l->woken(l);
		}
		for (uint32_t i = 3; i < n; i++) {
			if ((p[i].revents & POLLOUT) != 0) {
				push(&l->client[who[i]]);
			}
			if ((p[i].revents & ~POLLOUT) != 0) {
				hear(l, who[i]);
			}
		}
		if (p[1].revents != 0) {
			let_in(l);
		}
	}
	throw_out(l);
	l->back->tick(l->b, l->now());
	phone_service_tick(l->service, l->now(), l->wall());
	return there;
}
