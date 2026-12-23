/* SPDX-License-Identifier: MIT-0 */
/*
 * The Pixel 10's always-on core (the AoC), as the kernel's other drivers use it (hakios.lga_aoc.c): the sound, the
 * sensors and the touch screen's bus are services of the firmware that runs there, each with a name. A driver opens a
 * service by its name, sends it messages and gets its messages back.
 *
 * A port may be opened at any time, also long before the AoC runs, and stays good when the AoC crashes and is started
 * again: online() says when the service is there and when it is gone. A port of a service this firmware does not have
 * never comes online. While it is not online, sending and receiving fail at once.
 *
 * There are two kinds of service, and the firmware says which one each is:
 *   queue   whole messages, each no longer than the service's slots. One send is one message, one receive is one
 *   ring    a stream of bytes. A send puts all of its bytes in or none; a receive takes what is there, up to `room`
 *
 * Who may call what: online() and arrived() come from one thread of the AoC driver's, one at a time, with no lock held.
 * They may call anything here but hakios_lga_aoc_close(), and are to be short: every other service waits for them.
 * Everything else sleeps, and is for a thread, not for an interrupt. One port may be used from two threads if one of them
 * sends and the other receives; two that both send, or both receive, take turns by a lock of their own.
 *
 * The functions return NULL when it is done, else why not, as a sentence for the log. Without lga_aoc=5 on the command
 * line nothing is started, and hakios_lga_aoc_open() says so.
 */
#ifndef _HAKIOS_LGA_AOC_H_
#define _HAKIOS_LGA_AOC_H_

#include <stdbool.h>
#include <stdint.h>

#define LGA_AOC_NAME_MAX        31              /* a service's name, without its end */

struct lga_aoc_port;

struct lga_aoc_client {
	const char *service;                    /* its name; it has to stay where it is for as long as the port is open */
	void (*online)(void *ctx, bool online); /* NULL: not wanted. false: what was sent and not answered is lost */
	void (*arrived)(void *ctx);             /* the service rang: something to read, or room to write again. NULL: not wanted */
	void *ctx;
};

const char *hakios_lga_aoc_open(const struct lga_aoc_client *client, struct lga_aoc_port **port);
/* after it neither function of the client's is called again */
void hakios_lga_aoc_close(struct lga_aoc_port *port);

/* waits at most wait_ms for room (0: not at all) */
const char *hakios_lga_aoc_send(struct lga_aoc_port *port, const void *bytes, uint32_t n, uint32_t wait_ms);
/*
 * Waits at most wait_ms for something (0: not at all). Nothing there is not a failure: NULL, and *n is 0. A message longer
 * than `room` is one: it is thrown away, and the next one can be read.
 */
const char *hakios_lga_aoc_receive(struct lga_aoc_port *port, void *out, uint32_t room, uint32_t *n, uint32_t wait_ms);

/* how full a port is: bytes of a ring, messages of a queue. A direction the service does not have has a size of 0 */
struct lga_aoc_level {
	bool ring;
	uint32_t to_size, to_waiting;           /* to the AoC: how much fits, how much it has not taken yet */
	uint32_t from_size, from_waiting;       /* from it: how much fits, how much is there to receive */
	uint32_t message_max;                   /* a queue's longest message to the AoC */
};
const char *hakios_lga_aoc_level(struct lga_aoc_port *port, struct lga_aoc_level *level);
/* what is waiting to be received is thrown away */
const char *hakios_lga_aoc_discard(struct lga_aoc_port *port);

/* the firmware that runs; false: none */
struct lga_aoc_about {
	uint32_t firmware, hardware;            /* its own numbers */
	char firmware_name[48];
	uint64_t clock_offset;                  /* its clock is the CPU's counter (CNTVCT_EL0) less this: for its time stamps */
	uint32_t services;
	uint32_t starts, crashes;               /* since this kernel started */
};
bool hakios_lga_aoc_about(struct lga_aoc_about *about);

/* a client whose service no longer answers says so. The AoC is taken for crashed: every port goes offline */
void hakios_lga_aoc_unresponsive(struct lga_aoc_port *port, const char *why);

#endif /* _HAKIOS_LGA_AOC_H_ */
