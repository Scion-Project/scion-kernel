// SPDX-License-Identifier: MIT-0
/*
 * A model of Trusty for tools/trusty_test.c: it answers the SMCs, takes FF-A's descriptions apart by its own reading
 * of the layouts, offers a device table, runs the two queues from its side, and has three services (one echoes, one
 * refuses, one never answers). It counts as a violation anything a real Trusty would not have been given correctly.
 * Every number of the protocols is restated here, not taken from the headers under test.
 */
#ifndef TRUSTY_MODEL_H
#define TRUSTY_MODEL_H

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

enum { TABLE_SIZE = 16 + 3 * 4 + 40 + 68 + 4 + 64 + 72, NOTIFY_DEV = 5, NOTIFY_RX = 11, NOTIFY_TX = 12, REMOTE0 = 77 };

struct share { uint64_t handle; uint8_t *va; uint32_t bytes; uint8_t perm; };
struct out { uint32_t from, to, len, rawlen; uint8_t body[1200]; bool bad_id; };

static struct model {
	/* what this Trusty is */
	uint32_t ffa_version, qnum[2], qalign, msg_max, config_len, table_max;
	int api, start_ret, descr_ret, nop_intr;
	const char *build;
	bool no_share, no_id, share_refused, premapped, map_refused, no_ipc, never_online, tx_deaf, forever;
	/* a standard call's interruptions, in order */
	int script[6];
	unsigned n_script, at_script;
	bool pending;
	int pend_code;
	uint32_t pend[4];
	unsigned pend_sleeps;
	/* state */
	uint8_t *txp, *descr, *vd, *q[2];
	uint32_t descr_bytes;
	struct share sh[64];
	unsigned n_sh, n_out, n_conn;
	uint16_t seen[2], used[2];
	bool mapped, started;
	struct out out[16];
	uint32_t conn_local[8], conn_remote[8];
	/* the machine */
	uint64_t now;
	unsigned sleeps, smcs, violations, unmaps;
	int fail_alloc, zero_pa;
	uint8_t *allocs[128];
	unsigned n_allocs;
	uint32_t page;
} M;

static uint16_t g16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t g32(const uint8_t *p) { return (uint32_t)g16(p) | (uint32_t)g16(p + 2) << 16; }
static uint64_t g64(const uint8_t *p) { return g32(p) | (uint64_t)g32(p + 4) << 32; }
static void p16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void p32(uint8_t *p, uint32_t v) { p16(p, v); p16(p + 2, v >> 16); }

static struct share *
share_of(uint64_t handle)
{
	for (unsigned i = 0; i < M.n_sh; i++) {
		if (M.sh[i].handle == handle) {
			return &M.sh[i];
		}
	}
	M.violations++;
	return NULL;
}

/* FF-A's description of a share, read the way the specification lays it out. */
static uint32_t
model_mem_share(uint64_t r[8])
{
	const uint8_t *m = M.txp;
	const bool v11 = M.ffa_version >= 0x10001;
	const uint32_t emad = v11 ? 48 : 32;
	uint32_t comp, pages, ranges;
	struct share *s = &M.sh[M.n_sh];

	if (!M.mapped || r[1] != r[2] || M.n_sh >= 64) {
		M.violations++;
		return 0x84000060;
	}
	if (M.share_refused) {
		r[2] = (uint32_t)-1;
		return 0x84000060;
	}
	if (g16(m) != 9 || (v11 ? g16(m + 2) : m[2]) != 0x2f || g32(m + 28) != 1 ||
	    (v11 && (g32(m + 24) != 16 || g32(m + 32) != 48)) || g16(m + emad) != 0x8000) {
		M.violations++;
	}
	comp = g32(m + emad + 4);
	pages = g32(m + comp);
	ranges = g32(m + comp + 4);
	if (comp != emad + 16 || ranges != 1 || g32(m + comp + 16 + 8) != pages || r[1] != comp + 32 || pages == 0) {
		M.violations++;         /* every buffer here is one run of neighbours */
		return 0x84000060;
	}
	s->va = (uint8_t *)(uintptr_t)g64(m + comp + 16);
	s->bytes = pages * 4096;
	s->perm = m[emad + 2];
	s->handle = 0x100000000ULL * (M.n_sh + 3) + 0x40 + M.n_sh;      /* both halves matter */
	M.n_sh++;
	r[2] = (uint32_t)s->handle;
	r[3] = s->handle >> 32;
	return 0x84000061;
}

static void
model_table(void)
{
	uint8_t *d = M.descr;
	uint32_t off = 16 + 3 * 4;

	memset(d, 0, M.descr_bytes);
	p32(d, 1);
	p32(d + 4, 3);
	p32(d + 16, off);               /* another kind of entry */
	p32(d + off, 2);
	off += 40;
	p32(d + 20, off);               /* a device that is not the message device */
	p32(d + off, 3);
	p32(d + off + 4, 99);
	d[off + 4 + 21] = 2;
	off += 4 + 64;
	p32(d + 24, off);
	p32(d + off, 3);
	M.vd = d + off + 4;
	p32(M.vd, M.no_ipc ? 12 : 13);
	p32(M.vd + 4, NOTIFY_DEV);
	p32(M.vd + 12, 0xdead);         /* the driver has to clear its features */
	p32(M.vd + 16, M.config_len);
	M.vd[21] = 2;
	for (unsigned q = 0; q < 2; q++) {
		p32(M.vd + 24 + q * 20 + 4, M.qalign);
		p32(M.vd + 24 + q * 20 + 8, M.qnum[q]);
		p32(M.vd + 24 + q * 20 + 12, q ? NOTIFY_TX : NOTIFY_RX);
	}
	p32(M.vd + 64, M.table_max ? M.table_max : M.msg_max);
	p32(M.vd + 68, 4096);
}

static void
model_say(uint32_t from, uint32_t to, const uint8_t *body, uint32_t len)
{
	struct out *o = &M.out[M.n_out++];

	memset(o, 0, sizeof(*o));
	o->from = from;
	o->to = to;
	o->len = len;
	o->rawlen = len + 16;
	memcpy(o->body, body, len);
}

static void
model_ctrl(uint32_t type, const uint32_t *words, unsigned n)
{
	uint8_t b[64] = { 0 };

	p32(b, type);
	p32(b + 4, n * 4);
	for (unsigned i = 0; i < n; i++) {
		p32(b + 8 + i * 4, words[i]);
	}
	model_say(53, 53, b, 8 + n * 4);
}

static void
model_message(const uint8_t *b, uint32_t len)
{
	const uint32_t from = g32(b), to = g32(b + 4), blen = g16(b + 12);
	const uint8_t *body = b + 16;

	if (len < 16 || blen + 16 != len || g32(b + 8) != 0 || g16(b + 14) != 0) {
		M.violations++;
		return;
	}
	if (to == 53) {
		const char *name = (const char *)body + 8;
		uint32_t rsp[5] = { from, 0, REMOTE0 + M.n_conn, 1000, 8 };

		if (blen != 8 + 256 || g32(body) != 3 || g32(body + 4) != 256 || from < 1024 || body[8 + 255] != 0) {
			M.violations++;
			return;
		}
		for (unsigned i = 0; i < M.n_conn; i++) {
			if (M.conn_local[i] == from) {
				M.violations++;         /* an address asked for twice */
			}
		}
		if (!strcmp(name, "com.model.silent")) {
			return;
		}
		if (!strcmp(name, "com.model.echo") || !strcmp(name, "com.model.short")) {
			if (!strcmp(name, "com.model.short")) {
				rsp[3] = 64;
			}
			M.conn_local[M.n_conn] = from;
			M.conn_remote[M.n_conn++] = rsp[2];
		} else {
			rsp[1] = 0xfffffff0;
			rsp[2] = 0;
		}
		model_ctrl(4, rsp, 5);
		return;
	}
	for (unsigned i = 0; i < M.n_conn; i++) {
		if (M.conn_local[i] == from && M.conn_remote[i] == to) {
			uint8_t reply[1200];

			for (uint32_t k = 0; k < blen; k++) {
				reply[k] = (uint8_t)(body[k] + 1);
			}
			model_say(to, from, reply, blen);
			if (blen && body[0] == 0xee) {
				model_say(to, from, reply, blen);       /* a service that answers twice */
			}
			return;
		}
	}
	M.violations++;
}

static void
model_used(unsigned q, uint32_t id, uint32_t len)
{
	const uint32_t num = M.qnum[q];
	uint8_t *used = M.q[q] + ((num * 16 + 2 * (3 + num) + M.qalign - 1) & ~(M.qalign - 1));

	p32(used + 4 + (M.used[q] % num) * 8, id);
	p32(used + 4 + (M.used[q] % num) * 8 + 4, len);
	M.used[q]++;
	p16(used + 2, M.used[q]);
}

/* Trusty given the CPU: this side's messages taken, Trusty's put into the buffers it was offered. */
static void
model_run(void)
{
	if (!M.started) {
		return;
	}
	for (unsigned q = 0; q < 2; q++) {
		const uint32_t num = M.qnum[q];
		const uint8_t *avail = M.q[q] + num * 16;

		while (M.seen[q] != g16(avail + 2)) {
			const uint32_t id = g16(avail + 4 + 2 * (M.seen[q] % num));
			const uint8_t *d = M.q[q] + id * 16;
			struct share *s = id < num ? share_of(g64(d)) : NULL;
			const uint32_t len = g32(d + 8), flags = g16(d + 12);

			if (!s || len > M.msg_max || len > s->bytes || g16(d + 14) != 0) {
				M.violations++;
				return;
			}
			if (q == 1) {
				if (M.tx_deaf) {
					break;
				}
				if (flags != 0 || s->perm != 1) {
					M.violations++;
				}
				model_message(s->va, len);
				model_used(1, id, 0);
				M.seen[q]++;
				continue;
			}
			if (M.n_out == 0) {
				break;
			}
			if (flags != 2 || s->perm != 2 || len < M.out[0].rawlen) {
				M.violations++;
			}
			p32(s->va, M.out[0].from);
			p32(s->va + 4, M.out[0].to);
			p32(s->va + 8, 0);
			p16(s->va + 12, M.out[0].len);
			p16(s->va + 14, 0);
			memcpy(s->va + 16, M.out[0].body, M.out[0].len);
			model_used(0, M.out[0].bad_id ? 99 : id, M.out[0].rawlen);
			memmove(&M.out[0], &M.out[1], sizeof(M.out[0]) * --M.n_out);
			M.seen[q]++;
		}
	}
}

static int32_t
model_std(uint32_t fn, uint32_t a0, uint32_t a1, uint32_t a2)
{
	const uint64_t handle = a0 | (uint64_t)a1 << 32;
	struct share *s;

	switch (fn) {
	case 0x3c000003:
		if (M.nop_intr > 0) {
			M.nop_intr--;
			return -14;
		}
		if (a0 == 0x32000019) {
			if (a1 != NOTIFY_DEV || (a2 != NOTIFY_RX && a2 != NOTIFY_TX) || !M.started) {
				M.violations++;
			}
		} else if (a0 != 0 || a1 != 0 || a2 != 0) {
			M.violations++;
		}
		model_run();
		return -15;
	case 0x32000014:
		s = share_of(handle);
		if (!s || s->perm != 2 || a2 != s->bytes) {
			M.violations++;
			return -2;
		}
		M.descr = s->va;
		M.descr_bytes = s->bytes;
		model_table();
		return M.descr_ret ? M.descr_ret : (int32_t)TABLE_SIZE;
	case 0x32000017:
		if (a0 != NOTIFY_DEV || M.started) {
			M.violations++;
		}
		return 0;
	case 0x32000015:
		if (!M.descr || share_of(handle) == NULL || share_of(handle)->va != M.descr || M.vd[20] != 7 || g32(M.vd + 12) != 0 ||
		    a2 != TABLE_SIZE) {
			M.violations++;
			return -2;
		}
		if (M.start_ret) {
			return M.start_ret;
		}
		for (unsigned q = 0; q < 2; q++) {
			const uint8_t *e = M.vd + 24 + q * 20;
			const uint32_t num = M.qnum[q];

			s = share_of(g32(e) | (uint64_t)g32(e + 16) << 32);
			if (!s || s->perm != 2 ||
			    s->bytes < ((num * 16 + 2 * (3 + num) + M.qalign - 1) & ~(M.qalign - 1)) + 6 + 8 * num) {
				M.violations++;
				return -2;
			}
			M.q[q] = s->va;
		}
		M.started = true;
		if (!M.never_online) {
			model_ctrl(1, NULL, 0);
		}
		return 0;
	default:
		M.violations++;
		return -1;
	}
}

static void
model_smc(void *ctx, uint64_t r[8])
{
	const uint32_t fn = (uint32_t)r[0], a0 = (uint32_t)r[1];
	static const int restart_of[] = { [3] = 0x3c000000, [12] = 0x3c000002, [13] = 0x3c000000 };
	int32_t ret;

	(void)ctx;
	M.smcs++;
	if (M.pending) {
		const bool busy = M.pend_code == -5, slept = M.sleeps != M.pend_sleeps;

		if (busy ? (fn != M.pend[0] || a0 != M.pend[1] || r[2] != M.pend[2] || r[3] != M.pend[3])
		         : fn != (uint32_t)restart_of[-M.pend_code]) {
			M.violations++;
		}
		if ((busy || M.pend_code == -13) && !slept) {
			M.violations++;
		}
	} else if (fn >> 24 == 0x32 || fn == 0x3c000003) {
		M.pend[0] = fn; M.pend[1] = a0; M.pend[2] = (uint32_t)r[2]; M.pend[3] = (uint32_t)r[3];
	}
	if (fn >> 24 == 0x32 || fn >> 24 == 0x3c) {
		if (M.forever || M.at_script < M.n_script) {
			M.pending = true;
			M.pend_code = M.forever ? -3 : M.script[M.at_script++];
			M.pend_sleeps = M.sleeps;
			r[0] = (uint32_t)M.pend_code;
			return;
		}
		M.pending = false;
		r[0] = (uint32_t)model_std(M.pend[0], M.pend[1], M.pend[2], M.pend[3]);
		return;
	}
	switch (fn) {
	case 0xbc00000a:
		ret = a0 == 0xffffffff ? (int32_t)strlen(M.build) : a0 < strlen(M.build) ? (uint8_t)M.build[a0] : -2;
		break;
	case 0xbc00000b:
		ret = a0 == 5 ? M.api : -1;
		break;
	case 0x84000063:
		ret = a0 == 0x10001 ? (int32_t)M.ffa_version : -1;
		break;
	case 0x84000064:
		ret = (a0 == 0x84000073 && !M.no_share) ? (int32_t)0x84000061 : (int32_t)0x84000060;
		break;
	case 0x84000069:
		ret = M.no_id ? (int32_t)0x84000060 : (int32_t)0x84000061;
		r[2] = 9;
		break;
	case 0xc4000066:
		if (M.premapped || M.map_refused) {
			ret = (int32_t)0x84000060;
			r[2] = (uint32_t)(M.map_refused ? -2 : -6);
			break;
		}
		if (r[3] != 1 || r[1] == r[2] || !r[1] || !r[2] || M.mapped) {
			M.violations++;
		}
		M.txp = (uint8_t *)(uintptr_t)r[1];
		M.mapped = true;
		ret = (int32_t)0x84000061;
		break;
	case 0x84000067:
		if (r[1] != 9u << 16) {
			M.violations++;
		}
		M.premapped = false;
		M.unmaps++;
		ret = (int32_t)0x84000061;
		break;
	case 0x84000073:
		ret = (int32_t)model_mem_share(r);
		break;
	default:
		M.violations++;
		ret = -1;
	}
	r[0] = (uint32_t)ret;
}

static void model_sleep(void *ctx, uint32_t ms) { (void)ctx; M.sleeps++; M.now += ms; }
static uint64_t model_now(void *ctx) { (void)ctx; return M.now; }

static uint8_t *
model_pages(void *ctx, uint32_t bytes)
{
	uint8_t *p;

	(void)ctx;
	if (bytes % M.page != 0) {
		M.violations++;
	}
	if (M.fail_alloc > 0 && --M.fail_alloc == 0) {
		return NULL;
	}
	p = aligned_alloc(M.page, bytes);
	memset(p, 0, bytes);
	M.allocs[M.n_allocs++] = p;
	return p;
}

static uint64_t
model_pa(void *ctx, const uint8_t *va)
{
	(void)ctx;
	if (M.zero_pa > 0 && --M.zero_pa == 0) {
		return 0;
	}
	return (uint64_t)(uintptr_t)va;
}

#endif
