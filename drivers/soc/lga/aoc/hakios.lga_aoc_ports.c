/* SPDX-License-Identifier: MIT-0 */
/*
 * The services of the Pixel 10's always-on core as other drivers use them (hakios.lga_aoc.h says how): a table of ports,
 * each a name, and while the firmware runs the service of that name. The bytes are moved by hakios.aoc_ipc.h.
 *
 * One lock for all of it, held while bytes are copied and never while a client is called. The driver's one thread
 * (hakios.lga_aoc.c) is alone in putting ports online and offline and in calling clients, so a client hears "online" before
 * the first "arrived", and "offline" after the last.
 */
#include <stdbool.h>
#include <stdint.h>
#include <kern/clock.h>
#include <kern/locks.h>
#include <mach/mach_types.h>
#include <sys/errno.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include <sys/param.h>
#include <sys/proc.h>
#include <sys/systm.h>
#include "hakios.lga_aoc.h"
#include "hakios.lga_aoc_internal.h"

#define PORTS                   16
#define SLICE_MS                20              /* a sleeper looks again this often, bell or not */

struct lga_aoc_port {
	const struct lga_aoc_client *client;    /* NULL: free */
	struct lga_aoc_client kept;
	struct aoc_service service;
	bool online;
	bool told;                              /* the client heard "online" and not yet "offline" */
	bool calling;                           /* one of its functions is running */
};

static LCK_GRP_DECLARE(ports_group, "hakios.lga_aoc");
static LCK_MTX_DECLARE(ports_lock, &ports_group);
static struct lga_aoc_port ports[PORTS];
static struct aoc_ipc memory;                   /* of the firmware that runs now */
static const struct aoc_service *services;
static uint32_t service_count;                  /* 0: none runs */

static const char gone[] = "the always-on core does not run, or does not have this service";

/* with the lock: the client called without it */
static void
call_online(struct lga_aoc_port *p, bool online)
{
	const struct lga_aoc_client c = p->kept;

	p->told = online;
	if (c.online != NULL) {
		p->calling = true;
		lck_mtx_unlock(&ports_lock);
		c.online(c.ctx, online);
		lck_mtx_lock(&ports_lock);
		p->calling = false;
		wakeup(&p->calling);
	}
}

static void
call_arrived(struct lga_aoc_port *p)
{
	const struct lga_aoc_client c = p->kept;

	if (c.arrived != NULL) {
		p->calling = true;
		lck_mtx_unlock(&ports_lock);
		c.arrived(c.ctx);
		lck_mtx_lock(&ports_lock);
		p->calling = false;
		wakeup(&p->calling);
	}
}

const char *
hakios_lga_aoc_open(const struct lga_aoc_client *client, struct lga_aoc_port **port)
{
	struct lga_aoc_port *p = NULL;

	*port = NULL;
	if (!lga_aoc_may_be_used()) {
		return "lga_aoc=5 is not on the command line";
	}
	if (client->service == NULL || client->service[0] == 0 || strnlen(client->service, LGA_AOC_NAME_MAX + 1) > LGA_AOC_NAME_MAX) {
		return "no service can have that name";
	}
	lck_mtx_lock(&ports_lock);
	for (uint32_t i = 0; i < PORTS && p == NULL; i++) {
		p = ports[i].client == NULL ? &ports[i] : NULL;
	}
	if (p != NULL) {
		memset(p, 0, sizeof(*p));
		p->kept = *client;
		p->client = &p->kept;
	}
	/* before the thread can find it: online() may look at the caller's variable */
	*port = p;
	lck_mtx_unlock(&ports_lock);
	if (p == NULL) {
		return "every port of the always-on core is taken";
	}
	lga_aoc_bells_kick();                           /* it may run already */
	return NULL;
}

void
hakios_lga_aoc_close(struct lga_aoc_port *port)
{
	lck_mtx_lock(&ports_lock);
	port->online = false;
	wakeup(port);
	while (port->calling) {
		msleep(&port->calling, &ports_lock, PWAIT, "aoc-close", NULL);
	}
	port->client = NULL;
	lck_mtx_unlock(&ports_lock);
}

/* with the lock: sleeps until the service rang, or a slice of the wait is over. false: the wait is over */
static bool
wait_a_little(struct lga_aoc_port *p, uint32_t *wait_ms)
{
	uint32_t ms = *wait_ms < SLICE_MS ? *wait_ms : SLICE_MS;
	struct timespec ts = { 0, (long)ms * (long)NSEC_PER_MSEC };

	if (ms == 0) {
		return false;
	}
	msleep(p, &ports_lock, PWAIT, "aoc-port", &ts);
	*wait_ms -= ms;
	return true;
}

const char *
hakios_lga_aoc_send(struct lga_aoc_port *port, const void *bytes, uint32_t n, uint32_t wait_ms)
{
	const char *why;
	bool done = false, ring = false;
	uint32_t bell = 0;

	lck_mtx_lock(&ports_lock);
	do {
		if (!port->online) {
			why = gone;
			break;
		}
		why = aoc_way_send(&memory, &port->service.to, bytes, n, &done);
	} while (why == NULL && !done && wait_a_little(port, &wait_ms));
	if (done) {
		bell = port->service.bell_out;
		ring = !port->service.ring || port->service.push;
	}
	if (ring) {
		lga_aoc_bell_ring(bell);
	}
	lck_mtx_unlock(&ports_lock);
	return why != NULL ? why : done ? NULL : "the always-on core does not take what is sent to it";
}

const char *
hakios_lga_aoc_receive(struct lga_aoc_port *port, void *out, uint32_t room, uint32_t *n, uint32_t wait_ms)
{
	const char *why;

	*n = 0;
	lck_mtx_lock(&ports_lock);
	do {
		if (!port->online) {
			why = gone;
			break;
		}
		why = aoc_way_receive(&memory, &port->service.from, out, room, n);
	} while (why == NULL && *n == 0 && wait_a_little(port, &wait_ms));
	lck_mtx_unlock(&ports_lock);
	return why;
}

const char *
hakios_lga_aoc_level(struct lga_aoc_port *port, struct lga_aoc_level *level)
{
	const char *why = gone;

	memset(level, 0, sizeof(*level));
	lck_mtx_lock(&ports_lock);
	if (port->online) {
		const struct aoc_way *to = &port->service.to, *from = &port->service.from;

		why = NULL;
		level->ring = port->service.ring;
		level->to_size = aoc_way_room(to);
		level->to_waiting = aoc_way_waiting(&memory, to);
		level->from_size = aoc_way_room(from);
		level->from_waiting = aoc_way_waiting(&memory, from);
		level->message_max = !level->ring && to->slots != 0 ? to->size - AOC_SLOT_HEADER : 0;
	}
	lck_mtx_unlock(&ports_lock);
	return why;
}

const char *
hakios_lga_aoc_discard(struct lga_aoc_port *port)
{
	const char *why = gone;

	lck_mtx_lock(&ports_lock);
	if (port->online) {
		aoc_way_drop(&memory, &port->service.from);
		why = NULL;
	}
	lck_mtx_unlock(&ports_lock);
	return why;
}

void
hakios_lga_aoc_unresponsive(struct lga_aoc_port *port, const char *why)
{
	bool online;

	lck_mtx_lock(&ports_lock);
	online = port->online;
	lck_mtx_unlock(&ports_lock);
	if (online) {
		lga_aoc_give_up(port->kept.service, why);
	}
}

/* ---- the driver's thread ---- */

/* with the lock: ports whose service the firmware has, and who are not online yet */
static void
find_services(void)
{
	for (uint32_t i = 0; i < PORTS; i++) {
		struct lga_aoc_port *p = &ports[i];

		if (p->client == NULL || p->online || p->told) {
			continue;
		}
		for (uint32_t s = 0; s < service_count; s++) {
			if (strncmp(services[s].name, p->kept.service, AOC_NAME) == 0) {
				p->service = services[s];
				p->online = true;
				call_online(p, true);
				break;
			}
		}
	}
}

void
lga_aoc_ports_online(const struct aoc_ipc *shared, const struct aoc_service *list, uint32_t count)
{
	lck_mtx_lock(&ports_lock);
	memory = *shared;
	services = list;
	service_count = count;
	find_services();
	lck_mtx_unlock(&ports_lock);
}

void
lga_aoc_ports_serve(uint32_t bells)
{
	lck_mtx_lock(&ports_lock);
	find_services();
	for (uint32_t i = 0; i < PORTS; i++) {
		struct lga_aoc_port *p = &ports[i];

		if (p->client != NULL && p->online && (bells & (1u << p->service.bell_in)) != 0) {
			wakeup(p);
			call_arrived(p);
		}
	}
	lck_mtx_unlock(&ports_lock);
}

void
lga_aoc_ports_offline(void)
{
	lck_mtx_lock(&ports_lock);
	service_count = 0;
	for (uint32_t i = 0; i < PORTS; i++) {
		ports[i].online = false;                /* all of them before the first is told */
		wakeup(&ports[i]);
	}
	for (uint32_t i = 0; i < PORTS; i++) {
		if (ports[i].client != NULL && ports[i].told) {
			call_online(&ports[i], false);
		}
	}
	lck_mtx_unlock(&ports_lock);
}
