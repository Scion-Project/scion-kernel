/*
 * Trusty's messages (TIPC) as bytes, in plain C with no kernel headers (tools/trusty_test.c). A message is a
 * 16-byte header (from, to, length) and a body. A service inside Trusty is a named port: this side asks the control
 * address to connect one of its own addresses to the port, and is answered with the service's address, to which
 * that channel's messages then go.
 *
 *   trusty_tipc_put()       a message's header written before its body
 *   trusty_tipc_take()      a received buffer taken apart; false if its lengths disagree
 *   trusty_tipc_conn_req()  the body that asks for a port
 *   trusty_tipc_ctrl()      a control message taken apart
 *
 * Sources: Trusty's tipc headers (trusty_ipc.h, tipc_virtio_dev.h; MIT) and the Pixel 10 Pro port's client
 * (blazer_aoc.c, MIT; see NOTICE).
 */
#ifndef _HAKIOS_TRUSTY_TIPC_H_
#define _HAKIOS_TRUSTY_TIPC_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "hakios.trusty_le.h"

#define TRUSTY_TIPC_HDR         16u             /* from, to, two reserved halves, length (16 bits), flags */
#define TRUSTY_TIPC_CTRL        53u             /* the control address */
#define TRUSTY_TIPC_LOCAL0      1024u           /* this side's first address */
#define TRUSTY_TIPC_NAME        256u            /* a port's name with its end, padded */
#define TRUSTY_TIPC_CONN_REQ_LEN (8u + TRUSTY_TIPC_NAME)

enum trusty_tipc_type {
	TRUSTY_TIPC_ONLINE = 1,
	TRUSTY_TIPC_OFFLINE = 2,
	TRUSTY_TIPC_CONN_REQ = 3,
	TRUSTY_TIPC_CONN_RSP = 4,
	TRUSTY_TIPC_DISC_REQ = 5,
};

struct trusty_tipc_msg {
	uint32_t from, to, len;
	const uint8_t *body;
};

struct trusty_tipc_ctrl {
	uint32_t type;
	/* CONN_RSP and DISC_REQ: this side's address it is about */
	uint32_t target;
	/* CONN_RSP: 0 for connected, the service's address, the longest message it takes */
	uint32_t status, remote, max_msg;
};

static inline void
trusty_tipc_put(uint8_t *b, uint32_t from, uint32_t to, uint16_t len)
{
	trusty_p32(b, from);
	trusty_p32(b + 4, to);
	trusty_p32(b + 8, 0);
	trusty_p16(b + 12, len);
	trusty_p16(b + 14, 0);
}

static inline bool
trusty_tipc_take(const uint8_t *b, uint32_t len, struct trusty_tipc_msg *m)
{
	if (len < TRUSTY_TIPC_HDR || (uint32_t)trusty_g16(b + 12) + TRUSTY_TIPC_HDR != len) {
		return false;
	}
	m->from = trusty_g32(b);
	m->to = trusty_g32(b + 4);
	m->len = len - TRUSTY_TIPC_HDR;
	m->body = b + TRUSTY_TIPC_HDR;
	return true;
}

/* m: TRUSTY_TIPC_CONN_REQ_LEN bytes. False for a name that is empty or too long. */
static inline bool
trusty_tipc_conn_req(uint8_t *m, const char *port)
{
	const size_t n = strlen(port);

	if (n == 0 || n >= TRUSTY_TIPC_NAME) {
		return false;
	}
	memset(m, 0, TRUSTY_TIPC_CONN_REQ_LEN);
	trusty_p32(m, TRUSTY_TIPC_CONN_REQ);
	trusty_p32(m + 4, TRUSTY_TIPC_NAME);
	memcpy(m + 8, port, n);
	return true;
}

static inline bool
trusty_tipc_ctrl(const struct trusty_tipc_msg *m, struct trusty_tipc_ctrl *c)
{
	uint32_t body;

	if (m->len < 8) {
		return false;
	}
	memset(c, 0, sizeof(*c));
	c->type = trusty_g32(m->body);
	body = trusty_g32(m->body + 4);
	if (body > m->len - 8) {
		return false;
	}
	if (c->type == TRUSTY_TIPC_CONN_RSP) {
		if (body < 20) {
			return false;
		}
		c->target = trusty_g32(m->body + 8);
		c->status = trusty_g32(m->body + 12);
		c->remote = trusty_g32(m->body + 16);
		c->max_msg = trusty_g32(m->body + 20);
	} else if (c->type == TRUSTY_TIPC_DISC_REQ) {
		if (body < 4) {
			return false;
		}
		c->target = trusty_g32(m->body + 8);
	}
	return true;
}

#endif
