/*
 * This kernel's link to Trusty: from nothing to channels with Trusty's services, in plain C with no kernel headers,
 * so that tools/trusty_test.c runs all of it against a model of Trusty on a computer (tools/trusty-test.sh). The
 * layers are beside this file: the calls (hakios.trusty_smc.h), shared memory (hakios.trusty_ffa.h), the queues
 * (hakios.trusty_vring.h) and the messages (hakios.trusty_tipc.h). The kernel's driver fills in the SMC, the sleep,
 * the memory and the clock.
 *
 *   trusty_link_identify()  Trusty's build, its API (5 is wanted) and FF-A: fast calls only, nothing shared
 *   trusty_link_up()        the message pages, Trusty's device table, the two queues and their buffers shared, the
 *                           device started, and Trusty's "online" waited for
 *   trusty_link_open()      a channel to a named port; NULL if the service refuses or does not answer
 *   trusty_link_send()      one message on a channel
 *   trusty_link_recv()      the next message on a channel, waited for; false when the time runs out
 *
 * Polled, from one CPU: Trusty runs only when called, so waiting is calling it (a NOP) and looking at the queue.
 * Every buffer is its own pages, shared once and never taken back. A stop (hakios.trusty_smc.h) ends the link for
 * the boot. A channel keeps one message that nobody is waiting for; a second is counted as lost: the services
 * spoken to answer a request with one reply.
 *
 * Sources: the layers' own, and the Pixel 10 Pro port's client (Anders Madsen, blazer_aoc.c, MIT; see NOTICE),
 * whose order of steps this is and which brought this link up on a Pixel 10 Pro. Not yet run by this kernel on a
 * phone.
 */
#ifndef _HAKIOS_TRUSTY_LINK_H_
#define _HAKIOS_TRUSTY_LINK_H_

#include "hakios.trusty_ffa.h"
#include "hakios.trusty_smc.h"
#include "hakios.trusty_tipc.h"
#include "hakios.trusty_vring.h"

#define TRUSTY_RX_BUFS          8u
#define TRUSTY_TX_BUFS          2u
#define TRUSTY_CHANS            4u
#define TRUSTY_BOX              1024u           /* the longest message a channel keeps */
#define TRUSTY_SHARE_PAGES      16u             /* the largest single thing shared, in FF-A's pages */
#define TRUSTY_MSG_MIN          512u            /* the device's longest message: no less, and no more than a page */
#define TRUSTY_ONLINE_MS        3000u
#define TRUSTY_CONNECT_MS       5000u
#define TRUSTY_POLL_MS          2u
#define TRUSTY_POLL_BURST       64u             /* messages taken in one look */

struct trusty_mem {
	uint8_t *(*pages)(void *ctx, uint32_t bytes);   /* zeroed, aligned to .page, never freed; NULL if none */
	uint64_t (*pa)(void *ctx, const uint8_t *va);   /* 0 if none */
	uint64_t (*now_ms)(void *ctx);
	void *ctx;
	uint32_t page;                                  /* the kernel's page: a multiple of FF-A's */
};

struct trusty_chan {
	uint32_t local, remote, status, max_msg;
	bool answered, open, full;
	uint32_t len, lost;
	uint8_t box[TRUSTY_BOX];
};

struct trusty_link {
	struct trusty_cpu cpu;
	struct trusty_mem mem;
	struct trusty_ffa ffa;
	int32_t api;
	uint8_t *tx_page, *rx_page, *descr, *vdev;
	uint64_t descr_handle;
	uint32_t descr_size, vdev_notify, msg_max;
	struct trusty_vq vq[2];                         /* 0: from Trusty. 1: to Trusty */
	uint8_t *rxbuf[TRUSTY_RX_BUFS], *txbuf[TRUSTY_TX_BUFS];
	uint64_t rxh[TRUSTY_RX_BUFS], txh[TRUSTY_TX_BUFS];
	unsigned tx_next, chans;
	bool online, up;
	uint32_t dropped, kick_errors;
	struct trusty_chan chan[TRUSTY_CHANS];
};

static inline bool
trusty_link_identify(struct trusty_link *l, char *build, size_t cap)
{
	if (!trusty_build(&l->cpu, build, cap)) {
		return false;
	}
	l->api = trusty_call32(&l->cpu, TRUSTY_FC_API_VERSION, TRUSTY_API, 0, 0);
	if (l->cpu.stopped) {
		return false;
	}
	if (l->api != TRUSTY_API) {
		return trusty_stop(&l->cpu, "Trusty does not speak API 5");
	}
	return trusty_ffa_identify(&l->cpu, &l->ffa);
}

static inline uint8_t *
trusty_link_pages(struct trusty_link *l, uint32_t bytes, uint32_t *rounded)
{
	uint8_t *p;

	bytes = (bytes + l->mem.page - 1) / l->mem.page * l->mem.page;
	p = l->mem.pages(l->mem.ctx, bytes);
	if (!p) {
		trusty_stop(&l->cpu, "no memory for the link");
	}
	if (rounded) {
		*rounded = bytes;
	}
	return p;
}

/* bytes: whole kernel pages, as trusty_link_pages() rounded them. */
static inline bool
trusty_link_share(struct trusty_link *l, const uint8_t *va, uint32_t bytes, uint8_t perm, uint64_t *handle)
{
	uint64_t pa[TRUSTY_SHARE_PAGES];
	const uint32_t pages = bytes / TRUSTY_FFA_PAGE;

	if (pages == 0 || pages > TRUSTY_SHARE_PAGES) {
		return trusty_stop(&l->cpu, "a buffer too large to share");
	}
	for (uint32_t i = 0; i < pages; i++) {
		pa[i] = l->mem.pa(l->mem.ctx, va + i * TRUSTY_FFA_PAGE);
		if (pa[i] == 0 || (pa[i] & (TRUSTY_FFA_PAGE - 1)) != 0) {
			return trusty_stop(&l->cpu, "a shared page without a physical address");
		}
	}
	return trusty_ffa_share(&l->cpu, &l->ffa, l->tx_page, pa, pages, perm, handle);
}

static inline void
trusty_link_kick(struct trusty_link *l, unsigned q)
{
	const int32_t ret = trusty_nop(&l->cpu, TRUSTY_NC_VDEV_KICK_VQ, l->vdev_notify, l->vq[q].notify);

	if (ret != TRUSTY_ERR_NOP_DONE && ret != 0) {
		l->kick_errors++;
	}
}

static inline struct trusty_chan *
trusty_link_chan(struct trusty_link *l, uint32_t local)
{
	for (unsigned i = 0; i < l->chans; i++) {
		if (l->chan[i].local == local) {
			return &l->chan[i];
		}
	}
	return NULL;
}

static inline void
trusty_link_message(struct trusty_link *l, const uint8_t *b, uint32_t len)
{
	struct trusty_tipc_msg m;
	struct trusty_tipc_ctrl c;
	struct trusty_chan *ch;

	if (!trusty_tipc_take(b, len, &m)) {
		l->dropped++;
		return;
	}
	if (m.to == TRUSTY_TIPC_CTRL) {
		if (!trusty_tipc_ctrl(&m, &c)) {
			l->dropped++;
		} else if (c.type == TRUSTY_TIPC_ONLINE) {
			l->online = true;
		} else if (c.type == TRUSTY_TIPC_OFFLINE) {
			l->online = false;
		} else if (c.type == TRUSTY_TIPC_CONN_RSP && (ch = trusty_link_chan(l, c.target)) != NULL && !ch->answered) {
			ch->status = c.status;
			ch->remote = c.remote;
			ch->max_msg = c.max_msg;
			ch->open = c.status == 0;
			ch->answered = true;
		} else if (c.type == TRUSTY_TIPC_DISC_REQ && (ch = trusty_link_chan(l, c.target)) != NULL) {
			ch->open = false;
		} else {
			l->dropped++;
		}
		return;
	}
	ch = trusty_link_chan(l, m.to);
	if (!ch || !ch->open || m.from != ch->remote) {
		l->dropped++;
	} else if (ch->full || m.len > TRUSTY_BOX) {
		ch->lost++;
	} else {
		memcpy(ch->box, m.body, m.len);
		ch->len = m.len;
		ch->full = true;
	}
}

static inline void
trusty_link_poll(struct trusty_link *l)
{
	uint32_t id, len;
	unsigned n = 0;

	while (n < TRUSTY_POLL_BURST && trusty_vq_pop(&l->vq[0], &id, &len)) {
		n++;
		if (id >= TRUSTY_RX_BUFS || len > l->msg_max) {
			trusty_stop(&l->cpu, "Trusty returned a buffer this side never gave it");
			return;
		}
		trusty_link_message(l, l->rxbuf[id], len);
		trusty_vq_add(&l->vq[0], (uint16_t)id, l->rxh[id], l->msg_max, TRUSTY_VQ_WRITE);
	}
	if (n) {
		trusty_link_kick(l, 0);
	}
	l->vq[1].last_used = trusty_vq_used_idx(&l->vq[1]);
}

static inline bool
trusty_link_wait(struct trusty_link *l, const bool *flag, uint32_t ms)
{
	const uint64_t end = l->mem.now_ms(l->mem.ctx) + ms;

	for (;;) {
		trusty_link_poll(l);
		if (*flag || l->cpu.stopped) {
			return *flag;
		}
		if (l->mem.now_ms(l->mem.ctx) >= end) {
			return false;
		}
		(void)trusty_nop(&l->cpu, 0, 0, 0);
		trusty_link_poll(l);
		if (*flag || l->cpu.stopped) {
			return *flag;
		}
		l->cpu.sleep_ms(l->cpu.ctx, TRUSTY_POLL_MS);
	}
}

static inline bool
trusty_link_queue(struct trusty_link *l, unsigned q)
{
	uint8_t *e = l->vdev + TRUSTY_VDEV_QUEUE0 + q * TRUSTY_VDEV_QUEUE;
	struct trusty_vq *v = &l->vq[q];
	uint32_t bytes;
	uint64_t handle;

	v->align = trusty_g32(e + 4);
	v->num = trusty_g32(e + 8);
	v->notify = trusty_g32(e + 12);
	if (!trusty_vq_sound(v->num, v->align)) {
		return trusty_stop(&l->cpu, "a queue Trusty describes that cannot be");
	}
	v->used_off = trusty_vq_used_off(v->num, v->align);
	v->base = trusty_link_pages(l, trusty_vq_bytes(v->num, v->align), &bytes);
	if (!v->base || !trusty_link_share(l, v->base, bytes, TRUSTY_FFA_RW, &handle)) {
		return false;
	}
	trusty_p32(e + 0, (uint32_t)handle);
	trusty_p32(e + 16, (uint32_t)(handle >> 32));
	return true;
}

static inline bool
trusty_link_up(struct trusty_link *l)
{
	uint32_t off, bytes, config;
	uint64_t tx_pa, rx_pa;
	int32_t size;

	if (l->up) {
		return true;
	}
	if (l->mem.page == 0 || l->mem.page % TRUSTY_FFA_PAGE != 0) {
		return trusty_stop(&l->cpu, "a kernel page FF-A's pages do not fill");
	}
	l->tx_page = trusty_link_pages(l, TRUSTY_FFA_PAGE, NULL);
	l->rx_page = trusty_link_pages(l, TRUSTY_FFA_PAGE, NULL);
	l->descr = trusty_link_pages(l, TRUSTY_FFA_PAGE, &bytes);
	if (!l->tx_page || !l->rx_page || !l->descr) {
		return false;
	}
	tx_pa = l->mem.pa(l->mem.ctx, l->tx_page);
	rx_pa = l->mem.pa(l->mem.ctx, l->rx_page);
	if (tx_pa == 0 || rx_pa == 0) {
		return trusty_stop(&l->cpu, "a message page without a physical address");
	}
	if (!trusty_ffa_mailboxes(&l->cpu, &l->ffa, tx_pa, rx_pa) ||
	    !trusty_link_share(l, l->descr, bytes, TRUSTY_FFA_RW, &l->descr_handle)) {
		return false;
	}
	size = trusty_std(&l->cpu, TRUSTY_SC_VIRTIO_DESCR, (uint32_t)l->descr_handle, (uint32_t)(l->descr_handle >> 32), bytes);
	if (l->cpu.stopped) {
		return false;
	}
	if (size < (int32_t)TRUSTY_RSC_HDR || (uint32_t)size > bytes) {
		return trusty_stop(&l->cpu, "Trusty gave no table of its devices");
	}
	l->descr_size = (uint32_t)size;
	off = trusty_rsc_ipc(l->descr, l->descr_size);
	if (off == 0) {
		return trusty_stop(&l->cpu, "Trusty's table has no message device");
	}
	l->vdev = l->descr + off;
	l->vdev_notify = trusty_g32(l->vdev + TRUSTY_VDEV_NOTIFY);
	config = trusty_g32(l->vdev + TRUSTY_VDEV_CONFIG_LEN);
	l->msg_max = config >= 4 ? trusty_g32(l->vdev + TRUSTY_VDEV_SIZE) : TRUSTY_FFA_PAGE;
	if (l->msg_max < TRUSTY_MSG_MIN || l->msg_max > l->mem.page) {
		return trusty_stop(&l->cpu, "the message device's longest message is not usable");
	}
	trusty_p32(l->vdev + TRUSTY_VDEV_GFEATURES, 0);         /* no features asked for */
	if (!trusty_link_queue(l, 0) || !trusty_link_queue(l, 1)) {
		return false;
	}
	if (l->vq[0].num < TRUSTY_RX_BUFS || l->vq[1].num < TRUSTY_TX_BUFS) {
		return trusty_stop(&l->cpu, "a queue too short for this side's buffers");
	}
	for (unsigned i = 0; i < TRUSTY_RX_BUFS; i++) {
		l->rxbuf[i] = trusty_link_pages(l, l->mem.page, &bytes);
		if (!l->rxbuf[i] || !trusty_link_share(l, l->rxbuf[i], bytes, TRUSTY_FFA_RW, &l->rxh[i])) {
			return false;
		}
		trusty_vq_add(&l->vq[0], (uint16_t)i, l->rxh[i], l->msg_max, TRUSTY_VQ_WRITE);
	}
	for (unsigned i = 0; i < TRUSTY_TX_BUFS; i++) {
		l->txbuf[i] = trusty_link_pages(l, l->mem.page, &bytes);
		if (!l->txbuf[i] || !trusty_link_share(l, l->txbuf[i], bytes, TRUSTY_FFA_RO, &l->txh[i])) {
			return false;
		}
	}
	(void)trusty_std(&l->cpu, TRUSTY_SC_VDEV_RESET, l->vdev_notify, 0, 0);
	l->vdev[TRUSTY_VDEV_STATUS] = TRUSTY_VDEV_OK;
	__sync_synchronize();
	if (trusty_std(&l->cpu, TRUSTY_SC_VIRTIO_START, (uint32_t)l->descr_handle, (uint32_t)(l->descr_handle >> 32),
	    l->descr_size) != 0) {
		return trusty_stop(&l->cpu, "Trusty would not start its devices");
	}
	if (!trusty_link_wait(l, &l->online, TRUSTY_ONLINE_MS)) {
		return trusty_stop(&l->cpu, "Trusty's message device never came online");
	}
	l->up = true;
	return true;
}

static inline bool
trusty_link_put(struct trusty_link *l, uint32_t from, uint32_t to, const uint8_t *data, uint32_t len)
{
	struct trusty_vq *tx = &l->vq[1];
	unsigned t;

	if (len > 0xffff || len + TRUSTY_TIPC_HDR > l->msg_max) {
		return false;
	}
	if ((uint16_t)(tx->avail_idx - tx->last_used) >= TRUSTY_TX_BUFS) {
		(void)trusty_nop(&l->cpu, 0, 0, 0);
		trusty_link_poll(l);
		if ((uint16_t)(tx->avail_idx - tx->last_used) >= TRUSTY_TX_BUFS) {
			return trusty_stop(&l->cpu, "Trusty stopped taking this side's messages");
		}
	}
	t = l->tx_next++ % TRUSTY_TX_BUFS;
	trusty_tipc_put(l->txbuf[t], from, to, (uint16_t)len);
	memcpy(l->txbuf[t] + TRUSTY_TIPC_HDR, data, len);
	trusty_vq_add(tx, (uint16_t)t, l->txh[t], len + TRUSTY_TIPC_HDR, 0);
	trusty_link_kick(l, 1);
	return !l->cpu.stopped;
}

static inline struct trusty_chan *
trusty_link_open(struct trusty_link *l, const char *port)
{
	uint8_t req[TRUSTY_TIPC_CONN_REQ_LEN];
	struct trusty_chan *ch;

	if (!l->up || l->cpu.stopped || l->chans >= TRUSTY_CHANS || !trusty_tipc_conn_req(req, port)) {
		return NULL;
	}
	ch = &l->chan[l->chans];
	memset(ch, 0, sizeof(*ch));
	ch->local = TRUSTY_TIPC_LOCAL0 + l->chans;
	l->chans++;                                     /* an address is used once, answered or not */
	if (!trusty_link_put(l, ch->local, TRUSTY_TIPC_CTRL, req, sizeof(req)) ||
	    !trusty_link_wait(l, &ch->answered, TRUSTY_CONNECT_MS)) {
		return NULL;
	}
	return ch->open ? ch : NULL;
}

static inline bool
trusty_link_send(struct trusty_link *l, struct trusty_chan *ch, const void *data, uint32_t len)
{
	if (!ch->open || (ch->max_msg != 0 && len > ch->max_msg)) {
		return false;
	}
	return trusty_link_put(l, ch->local, ch->remote, data, len);
}

/* The message's length in *len; false if none came in ms, the channel closed, or it does not fit cap (it is kept). */
static inline bool
trusty_link_recv(struct trusty_link *l, struct trusty_chan *ch, void *out, uint32_t cap, uint32_t *len, uint32_t ms)
{
	if (!ch->open && !ch->full) {
		return false;
	}
	if (!trusty_link_wait(l, &ch->full, ms) || ch->len > cap) {
		return false;
	}
	memcpy(out, ch->box, ch->len);
	*len = ch->len;
	ch->full = false;
	return true;
}

#endif
