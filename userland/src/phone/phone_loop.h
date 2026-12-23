/* SPDX-License-Identifier: MIT-0 */
/*
 * phone_loop.h: scion-phoned's one thread: the modem's device, the socket the programs come to, a line at a time each way, and the
 * clock. What the lines mean is phone_service.h's. POSIX only. Host test: tools/phone-test.sh (tools/phone/loop_test.c).
 *
 * THE DEVICE (/dev/scion-modem, the kernel's modem driver): one read or write is one whole message. A message of 8 bytes that
 * begins with 0xff is the driver's own: byte 1 says whether the modem talks (1) or went away (0). It comes first of all.
 */
#ifndef SCION_PHONE_LOOP_H
#define SCION_PHONE_LOOP_H

#include "phone_service.h"

#define PHONE_IN        9000u                   /* the longest line a program may say: a text of PHONE_LONG_TEXT in hex */
#define PHONE_OUT       (1024u * 1024u)         /* what may wait for a program that does not read, before it is thrown out */
#define PHONE_MESSAGE   4096u

struct phone_loop_client {
	int fd;                                 /* -1: free */
	bool dead;
	uint32_t in_n, out_n, out_room;
	char in[PHONE_IN], *out;
};

struct phone_loop {
	int modem, door, wake;                  /* wake: a pipe's end, a byte in it makes woken() be called; -1: none */
	int busy_ms, idle_ms;                   /* the longest wait while the modem starts or a call goes on, and else */
	bool here;                              /* the modem talks */
	uint64_t (*now)(void);                  /* milliseconds that do not jump and go on in sleep */
	int64_t (*wall)(void);
	uint8_t (*may)(int fd);                 /* who is at the other end: PHONE_FOR_..., 0: nobody we know */
	void (*woken)(struct phone_loop *l);
	struct phone_service *service;
	const struct phone_backend *back;
	void *b;
	struct phone_loop_client client[PHONE_CLIENTS];
};

void phone_loop_init(struct phone_loop *l, struct phone_service *service, const struct phone_backend *back, void *b, int modem, int door);
int phone_loop_door(const char *path);          /* the socket at `path`, for everybody: may() decides. -1: errno */
/* once around: waits for something to happen, at most as long as the modem's side may be left alone. False: the device is gone */
bool phone_loop_once(struct phone_loop *l);
bool phone_loop_write(struct phone_loop *l, const uint8_t *message, uint32_t n);
void phone_loop_line(struct phone_loop *l, uint32_t client, const char *line);

#endif /* SCION_PHONE_LOOP_H */
