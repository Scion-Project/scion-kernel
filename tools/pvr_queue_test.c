/* SPDX-License-Identifier: MIT-0 */
/*
 * Queues, jobs, the firmware's messages and what is done about trouble (drivers/gpu/pvr/queue, .../recovery) on a
 * computer, against the model of the firmware in tools/pvr_fw_model.h. tools/pvr-queue-test.sh builds and runs it, and
 * again against the headers with one mistake in each.
 */
#include "pvr_fw_model.h"
#include "hakios.pvr_queue.h"
#include "hakios.pvr_recovery.h"

static int checks, failed;
#define CHECK(x) do { checks++; if (!(x)) { failed++; if (failed < 20) printf("pvr_queue_test: FAILED line %d: %s\n", __LINE__, #x); } } while (0)

#define PA 0xb9f00000ull
static const struct pvr_share_io io = { wr32, rd32, NULL };
static struct pvr_pool pool;
static struct pvr_share share;
static uint32_t memctx;
static struct pvr_queue a, b;

static void
fresh(void)
{
	static const struct pvr_share_cfg cfg = { PA, 300000000u, 38400000u, 60000u, 3u, 3u, 0x13c000u };
	memset(mem, 0xa5, PVR71_RAW_SIZE);
	memset(&fw, 0, sizeof(fw));
	fw.reserved_pa = PA;
	CHECK(pvr_share_build(&io, &cfg, &share) == PVR_SHARE_OK && pvr_pool_init(&pool, &io, share.end) == 0);
	memctx = pvr_pool_take(&pool, 1);
	pvr_share_w64(&io, memctx, PA + memctx);
	wr32(NULL, memctx + 8, 0xffffffffu);
	CHECK(pvr_queue_open(&a, &pool, memctx, PVR71_ENGINE_NONE, 7, "first", flush) == 0);
	CHECK(pvr_queue_open(&b, &pool, memctx, PVR71_ENGINE_COMPUTE, 9, "a name of more than sixteen", flush) == 0);
	CHECK(fw.unflushed == 0);
}

static int
empty(struct pvr_queue *q, uint32_t *n)
{
	return pvr_queue_send(q, &share, PVR71_JOB_NOTHING, NULL, 0, NULL, 0, n, flush);
}

static void
test_bytes(void)
{
	uint32_t n = 0, ring;
	fresh();
	CHECK(memcmp(&mem[(a.context + 0x78) / 4], "first\0\0\0\0\0\0\0\0\0\0\0", 16) == 0 && memcmp(&mem[(b.context + 0x78) / 4], "a name of more \0", 16) == 0);
	CHECK(m(a.context + 0x6c) == 7 && m(a.context + 0xe0) == 0 && m(b.context + 0xe0) == 4 && m(a.context + 0x68) == (0x40000000u | memctx));
	ring = m(a.context + 4) - 0x40000000u;
	CHECK(empty(&a, &n) == 0 && n == 1 && fw.unflushed == 0 && a.ring.written == 0x40);
	{
		const uint32_t word = 0x40000000u | pvr_queue_word(&a, 1), open = m(ring + 0x10);
		const uint32_t want[16] = { 0x2abc00d4, 8, 1, 1, open, 0xc0de0000, 0x2abc80d2, 0, 1, 1, 0x2abc00d5, 8, 1, 1, word, 1 };
		CHECK(memcmp(&mem[ring / 4], want, 64) == 0 && open != word && m(open - 0x40000000u) == 0xc0de0000);
	}
	{
		const uint32_t kick[10] = { 0x2abc0065, 0, 0x40000000u | a.context, 0x40, 0x1fff, 0, 0, 0, 0, 0 };
		CHECK(memcmp(&mem[share.kccb / 4], kick, 40) == 0 && m(share.kccb_ctl) == 1);
	}
	CHECK(pvr_queue_job(&a, 1) == PVR_JOB_WAITING && pvr_queue_job(&a, 0) == PVR_JOB_UNKNOWN && pvr_queue_job(&a, 2) == PVR_JOB_UNKNOWN);
	CHECK(pvr_queue_look(&a) == 0 && !pvr_ring_drained(&a.ring));
	fw_run(&share);
	CHECK(pvr_queue_job(&a, 1) == PVR_JOB_WAITING);                 /* till it is looked at */
	CHECK(pvr_queue_look(&a) == 1 && pvr_queue_job(&a, 1) == PVR_JOB_DONE && pvr_ring_drained(&a.ring) && fw.n_ran == 1);
	mem[(m(a.context) - 0x40000000u + 8) / 4] = 0;
	CHECK(!pvr_ring_drained(&a.ring));
	CHECK(fw.wrong == 0);
}

/* the ring round many times with jobs of every size, the kernel's ring round too */
static void
test_wrap(void)
{
	static uint32_t body[PVR_RING_BODY_MAX + 4];
	uint32_t n = 0, sent = 0, full = 0, before;
	fresh();
	srand(2);
	while (sent < 5000) {
		const uint32_t words = 4 + 4 * ((uint32_t)rand() % (rand() % 8 ? 32 : PVR_RING_BODY_MAX / 4));
		int got;
		for (uint32_t i = 0; i < words; i++) body[i] = (sent + 1) << 16 | i;
		before = b.ring.written;
		got = pvr_queue_send(&b, &share, PVR71_JOB_COMPUTE, body, words, NULL, 0, &n, flush);
		CHECK(got == 0 || got == PVR_QUEUE_FULL);
		if (got == 0) {
			CHECK(n == ++sent && b.ring.written % 16 == 0 && b.ring.written < 0x2000);
		} else {
			full++;
			CHECK(b.ring.written == before && b.sent == sent);
			CHECK(b.sent != b.done);                        /* an empty ring takes any job */
		}
		if (got != 0 || rand() % 20 == 0) {
			fw_run(&share);
			(void)pvr_queue_look(&b);
			CHECK(b.done == sent && pvr_ring_drained(&b.ring));
		}
	}
	fw_run(&share);
	(void)pvr_queue_look(&b);
	CHECK(b.done == sent);
	CHECK(full > 100 && fw.n_ran == 5000 && fw.wrong == 0);
	/* refused whole */
	CHECK(pvr_queue_send(&b, &share, PVR71_JOB_COMPUTE, body, 6, NULL, 0, &n, flush) == PVR_QUEUE_BAD);
	CHECK(pvr_queue_send(&b, &share, PVR71_JOB_COMPUTE, body, PVR_RING_BODY_MAX + 4, NULL, 0, &n, flush) == PVR_QUEUE_BAD);
	CHECK(pvr_queue_send(&b, &share, PVR71_JOB_NOTHING, body, 4, NULL, 0, &n, flush) == PVR_QUEUE_BAD && b.sent == sent);
	{
		struct pvr_fence f[66] = { { pvr_queue_word(&a, 0) + 256, 0xc0de0000 } };
		struct pvr_job j = { .type = PVR71_JOB_NOTHING, .fences = f, .n_fences = 2, .done = f[0], .number = 1 };
		CHECK(pvr_ring_write(&a.ring, &j) == PVR_RING_BAD);
		j.n_fences = 0;
		CHECK(pvr_ring_write(&a.ring, &j) == PVR_RING_BAD);
		j.also = f[0];                          /* four pairs, but nothing it waits for */
		CHECK(pvr_ring_write(&a.ring, &j) == PVR_RING_BAD);
		j.also.word = 0;
		j.n_fences = 65;
		CHECK(pvr_ring_write(&a.ring, &j) == PVR_RING_BAD);
	}
	/* a read offset from nowhere */
	mem[(b.ring.ctl + 4) / 4] = 0x2000;
	CHECK(empty(&b, &n) == PVR_QUEUE_BAD);
	mem[(b.ring.ctl + 4) / 4] = 4;
	CHECK(empty(&b, &n) == PVR_QUEUE_BAD && b.sent == sent);
	/* the largest job into an empty ring, wherever that starts */
	for (uint32_t at = 0; at < PVR71_RING_SIZE; at += 16) {
		mem[(b.ring.ctl + 4) / 4] = b.ring.written = at;
		CHECK(pvr_queue_send(&b, &share, PVR71_JOB_COMPUTE, body, PVR_RING_BODY_MAX, NULL, 0, &n, flush) == 0);
		b.done = b.sent;
		mem[share.kccb_ctl / 4] = mem[(share.kccb_ctl + 4) / 4];
	}
}

/* a job with everything one can have: a fence of the caller's own, the piece for full lists behind its fence, two words
 * at the end, and a count for the firmware. In a ring of another size, with the context beside another queue's */
static void
test_pixels(void)
{
	static uint32_t body[148], spill[148];
	struct pvr_queue c;
	uint32_t n = 0, page, kick[7], ring, at = 0;
	int end;
	fresh();
	page = pvr_pool_take(&pool, 1);
	for (uint32_t i = 0; i < 148; i++) { body[i] = 0x100 + i; spill[i] = 0x200 + i; }
	CHECK(pvr_queue_open_at(&c, &pool, page + PVR71_SZ_CONTEXT, 0x8000, memctx, 3, 5, "pixels", flush) == 0 && c.n_pages == 9 && c.context == page + 0x1e0);
	ring = m(c.context + 4) - 0x40000000u;
	CHECK(m(m(c.context) - 0x40000000u + 0xc) == 0x7fff && m(page) == 0 && ring == c.pages + 0x1000 && m(page + 0x1e0 + 0xe0) == 3);
	{
		const struct pvr_task t = { .type = PVR71_JOB_FRAGMENT, .body = body, .spill = spill, .body_words = 148, .before = { page + 0x800, 11 },
			.partial = { page + 0x804, 12 }, .also = { page + 0x808, 13 }, .counters = page + 0x900 };
		const uint32_t w = 0x40000000u | page, open = 0x40000000u | (c.ring.ctl + 0x900);
		end = pvr_queue_stage(&c, &t, kick);
		CHECK(end == 0x10 + 8 + 0x10 + 8 + 0x10 + 592 + 0x10 + 592 + 0x10 + 16 && c.sent == 0 && c.ring.written == 0);
		CHECK(kick[0] == w + 0x1e0 && kick[1] == (uint32_t)end && kick[2] == 0x7fff && kick[3] == 1 && kick[4] == w + 0x900 && kick[5] == 0 && kick[6] == 0);
		const uint32_t a0[] = { 0x2abc00d4, 8, 1, 1, w + 0x800, 11, 0x2abc00d7, 8, 1, 1, w + 0x804, 12, 0x2abc80cc, 592, 1, 1 };
		const uint32_t a1[] = { 0x2abc80cb, 592, 1, 1 }, a2[] = { 0x2abc00d5, 16, 1, 1, 0x40000000u | pvr_queue_word(&c, 1), 1, w + 0x808, 13 };
		CHECK(memcmp(&mem[ring / 4], a0, sizeof(a0)) == 0); at = sizeof(a0);
		CHECK(memcmp(&mem[(ring + at) / 4], spill, 592) == 0); at += 592;
		CHECK(memcmp(&mem[(ring + at) / 4], a1, 16) == 0 && memcmp(&mem[(ring + at + 16) / 4], body, 592) == 0); at += 16 + 592;
		CHECK(memcmp(&mem[(ring + at) / 4], a2, sizeof(a2)) == 0 && at + sizeof(a2) == (uint32_t)end);
		CHECK(pvr_queue_keep(&c, &t, end) == 1 && c.sent == 1 && c.ring.written == (uint32_t)end);
		/* room for all of it but the last sixteen bytes */
		mem[(c.ring.ctl + 4) / 4] = 2 * (uint32_t)end;
		CHECK(pvr_queue_stage(&c, &t, kick) == PVR_QUEUE_FULL);
		mem[(c.ring.ctl + 4) / 4] = 2 * (uint32_t)end + 16;
		CHECK(pvr_queue_stage(&c, &t, kick) == 2 * end);
		mem[(c.ring.ctl + 4) / 4] = 0;
		/* without the second word at the end one fence more makes it whole */
		struct pvr_task u = t;
		u.also.word = 0;
		at = (uint32_t)end;
		end = pvr_queue_stage(&c, &u, kick);
		CHECK(end == 2 * (int)at && m(ring + at + 4) == 16 && m(ring + at + 24) == open && m(ring + end - 12) == 2 && m(ring + end - 20) == 8);
	}
	{
		static uint32_t large[PVR_RING_BODY_MAX];
		struct pvr_task t = { .type = PVR71_JOB_COMPUTE, .body = large, .spill = large, .body_words = 508 };
		CHECK(pvr_queue_stage(&b, &t, kick) == PVR_QUEUE_BAD);
		t.body_words = 500;                     /* and the longest pair there is */
		CHECK(pvr_queue_stage(&b, &t, kick) > 0);
		t.body_words = 504;
		CHECK(pvr_queue_stage(&b, &t, kick) == PVR_QUEUE_BAD);
	}
	CHECK(pvr_queue_kill(&c) == 1 && pvr_queue_close(&c, &pool) && pvr_pool_give(&pool, page, 1) == 0);
	/* a pool with a page and no more */
	while ((at = pvr_pool_take(&pool, 1)) != 0) page = at;
	CHECK(pvr_pool_give(&pool, page, 1) == 0);
	at = pool.taken;
	CHECK(pvr_queue_open(&c, &pool, memctx, 4, 6, "none", flush) == PVR_QUEUE_FULL && pool.taken == at && c.pages == 0);
}

static void
test_limits(void)
{
	uint32_t n = 0, x;
	fresh();
	/* 64 on their way and no more; the 65th uses the first one's word again */
	for (uint32_t i = 1; i <= PVR_QUEUE_JOBS; i++) CHECK(empty(&a, &n) == 0 && n == i);
	CHECK(empty(&a, &n) == PVR_QUEUE_FULL && a.sent == PVR_QUEUE_JOBS);
	fw_run(&share);
	CHECK(empty(&a, &n) == PVR_QUEUE_FULL && pvr_queue_look(&a) == PVR_QUEUE_JOBS && empty(&a, &n) == 0 && n == 65);
	CHECK(pvr_queue_job(&a, 65) == PVR_JOB_WAITING && pvr_queue_look(&a) == 0);
	fw_run(&share);
	CHECK(pvr_queue_look(&a) == 1);
	/* the kernel's ring full: the job is not the queue's */
	x = mem[(share.kccb_ctl + 4) / 4];
	mem[share.kccb_ctl / 4] = (x - 1) & 0x3ff;
	n = 99;
	CHECK(empty(&a, &n) == PVR_QUEUE_FULL && a.sent == 65 && n == 99 && a.ring.written == (65 * 0x40) % 0x2000);
	mem[share.kccb_ctl / 4] = x;
	CHECK(empty(&a, &n) == 0 && n == 66);
	fw_run(&share);
	CHECK(pvr_queue_look(&a) == 1 && fw.wrong == 0);
	/* numbers do not go round: another queue */
	a.sent = a.done = 0xffffffffu;
	CHECK(empty(&a, &n) == PVR_QUEUE_DEAD);
}

static void
test_waits(void)
{
	struct pvr_wait w[5];
	uint32_t a1 = 0, a2 = 0, a3 = 0, b1 = 0, b2 = 0, n = 0, taken;
	fresh();
	/* b1 is announced before a's work can finish, and does not run first */
	fw.hold_jobs = true;
	CHECK(empty(&a, &a1) == 0 && empty(&a, &a2) == 0);
	w[0] = (struct pvr_wait){ &a, a2 }; w[1] = (struct pvr_wait){ &a, a1 }; w[2] = (struct pvr_wait){ &b, 1 };
	CHECK(pvr_queue_send(&b, &share, PVR71_JOB_NOTHING, NULL, 0, w, 2, &b1, flush) == 0);
	CHECK(pvr_queue_send(&b, &share, PVR71_JOB_NOTHING, NULL, 0, &w[2], 1, &b2, flush) == 0);      /* its own queue's: no fence needed */
	CHECK(a.watched[a1] == 1 && a.watched[a2] == 1 && b.watched[b1] == 0);
	fw_run(&share);
	CHECK(fw.n_ran == 0 && m(b.context + 0x60) == (0x40000000u | pvr_queue_word(&a, a2)));
	w[0] = (struct pvr_wait){ &b, b2 };
	CHECK(pvr_queue_send(&a, &share, PVR71_JOB_NOTHING, NULL, 0, w, 1, &a3, flush) == 0);
	fw.hold_jobs = false;
	fw_run(&share);
	CHECK(fw.n_ran == 5 && fw.ran[0] == (7 << 16 | a1) && fw.ran[1] == (7 << 16 | a2) && fw.ran[2] == (9 << 16 | b1) && fw.ran[3] == (9 << 16 | b2) && fw.ran[4] == (7 << 16 | a3));
	/* a word another queue still looks at is not used again */
	CHECK(pvr_queue_look(&a) == 3);
	for (uint32_t i = 4; i <= 64; i++) { CHECK(empty(&a, &n) == 0); fw_run(&share); (void)pvr_queue_look(&a); }
	CHECK(empty(&a, &n) == PVR_QUEUE_FULL && a.sent == 64 && !pvr_queue_close(&a, &pool));
	CHECK(pvr_queue_look(&b) == 2 && a.watched[a1] == 0 && a.watched[a2] == 0 && b.watched[b2] == 0 && empty(&a, &n) == 0 && n == 65);
	/* waiting for what was never sent, for too many, for one long done */
	w[0] = (struct pvr_wait){ &a, 66 };
	CHECK(pvr_queue_send(&b, &share, PVR71_JOB_NOTHING, NULL, 0, w, 1, &n, flush) == PVR_QUEUE_BAD && b.sent == 2);
	w[0] = (struct pvr_wait){ &a, 1 };
	for (int i = 1; i < 5; i++) w[i] = w[0];
	CHECK(pvr_queue_send(&b, &share, PVR71_JOB_NOTHING, NULL, 0, w, 5, &n, flush) == PVR_QUEUE_BAD);
	fw_run(&share);
	CHECK(pvr_queue_look(&a) == 1);         /* and its word is another job's by now */
	CHECK(pvr_queue_send(&b, &share, PVR71_JOB_NOTHING, NULL, 0, w, 4, &n, flush) == 0 && a.watched[1] == 0);
	fw_run(&share);
	CHECK(pvr_queue_look(&b) == 1);
	/* closing */
	CHECK(empty(&b, &n) == 0 && !pvr_queue_close(&b, &pool));
	fw_run(&share);
	CHECK(!pvr_queue_close(&b, &pool) && pvr_queue_look(&b) == 1);
	taken = pool.taken;
	CHECK(pvr_queue_close(&b, &pool) && pool.taken == taken - PVR_QUEUE_PAGES && !pvr_queue_close(&b, &pool) && empty(&b, &n) == PVR_QUEUE_DEAD);
	CHECK(fw.wrong == 0);
}

static void
test_kill(void)
{
	struct pvr_wait w;
	uint32_t n = 0, a3 = 0, b1 = 0;
	fresh();
	CHECK(empty(&a, &n) == 0 && empty(&a, &n) == 0 && empty(&a, &a3) == 0);
	fw.hang_job = 7 << 16 | 2;
	w = (struct pvr_wait){ &a, a3 };
	CHECK(pvr_queue_send(&b, &share, PVR71_JOB_NOTHING, NULL, 0, &w, 1, &b1, flush) == 0);
	fw_run(&share);
	CHECK(fw.hung && fw.n_ran == 1);
	CHECK(pvr_queue_kill(&a) == 2 && pvr_queue_kill(&a) == 0);
	CHECK(pvr_queue_job(&a, 1) == PVR_JOB_DONE && pvr_queue_job(&a, 2) == PVR_JOB_FAILED && pvr_queue_job(&a, 3) == PVR_JOB_FAILED && pvr_queue_job(&a, 4) == PVR_JOB_UNKNOWN);
	CHECK(empty(&a, &n) == PVR_QUEUE_DEAD && pvr_queue_look(&a) == 0 && pvr_queue_job(&a, 2) == PVR_JOB_FAILED);
	CHECK(pvr_queue_send(&b, &share, PVR71_JOB_NOTHING, NULL, 0, &w, 1, &n, flush) == PVR_QUEUE_BAD);
	/* who waited for it is let go, and holds its memory till it is done */
	CHECK(!pvr_queue_close(&a, &pool) && pvr_queue_look(&b) == 0);
	fw_run(&share);
	CHECK(pvr_queue_look(&b) == 1 && pvr_queue_job(&b, b1) == PVR_JOB_DONE && pvr_queue_close(&a, &pool));
	/* killed while it waits: the other one is not held */
	fresh();
	CHECK(empty(&a, &n) == 0);
	w = (struct pvr_wait){ &a, n };
	CHECK(pvr_queue_send(&b, &share, PVR71_JOB_NOTHING, NULL, 0, &w, 1, &b1, flush) == 0 && a.watched[1] == 1);
	CHECK(pvr_queue_kill(&b) == 1 && a.watched[1] == 0 && pvr_queue_close(&b, &pool));
	fw.n_contexts = 0;
}

static void
test_messages(void)
{
	uint32_t words[12] = { PVR71_MSG_RESET, 0, 7, 24, 4, 33, 1, 0, 0xba000000, 0, 0x55, 0x66 };
	struct pvr_fwmsg g;
	fresh();
	CHECK(pvr_fwmsg_take(&io, &share, &g, flush) == 0);
	CHECK(fw_say(&share, words, 12) && pvr_fwmsg_take(&io, &share, &g, flush) == 1 && pvr_fwmsg_take(&io, &share, &g, flush) == 0);
	CHECK(pvr_fwmsg_field(&g, 0) == PVR71_MSG_RESET && pvr_fwmsg_field(&g, PVR71_MR_CONTEXT) == 7 && pvr_fwmsg_field(&g, PVR71_MR_REASON) == 24 &&
	    pvr_fwmsg_field(&g, PVR71_MR_ENGINE) == 4 && pvr_fwmsg_field(&g, PVR71_MR_JOB) == 33 && pvr_fwmsg_field(&g, PVR71_MR_FLAGS) == PVR71_MR_PAGE_FAULT &&
	    pvr_fwmsg_field(&g, PVR71_MR_ROOT_PA) == 0xba000000 && pvr_fwmsg_field(&g, PVR71_MR_MMU) == 0x55 && g.word[27] == 0);
	/* round the ring, in order, never lost */
	for (uint32_t i = 0; i < 200; i++) {
		uint32_t in = 0;
		for (words[2] = i * 100; fw_say(&share, words, 12); words[2]++) in++;
		CHECK(in == 31);
		for (uint32_t k = 0; k < in; k++) CHECK(pvr_fwmsg_take(&io, &share, &g, flush) == 1 && g.word[2] == i * 100 + k);
		CHECK(pvr_fwmsg_take(&io, &share, &g, flush) == 0 && m(share.fwccb_ctl + 4) < 32);
		(void)fw_say(&share, words, 1); (void)pvr_fwmsg_take(&io, &share, &g, flush);
	}
	mem[share.fwccb_ctl / 4] = 32;
	CHECK(pvr_fwmsg_take(&io, &share, &g, flush) == -1);
	for (uint32_t i = 0; i < 40; i++) CHECK(pvr_fwmsg_reason(i) != NULL);
	CHECK(fw.wrong == 0);
}

static void
test_recovery(void)
{
	struct pvr_recovery r;
	struct pvr_fwmsg g;
	memset(&r, 0, sizeof(r)); memset(&g, 0, sizeof(g));
	CHECK(!pvr_recovery_may_send(&r) && pvr_recovery_restart(&r) == PVR_DO_NOTHING && r.health == PVR_DOWN);
	pvr_recovery_up(&r);
	CHECK(pvr_recovery_may_send(&r) && r.generation == 1);
	g.word[0] = PVR71_MSG_STATS;
	CHECK(pvr_recovery_message(&r, &g, 5) == PVR_DO_NOTHING && r.health == PVR_UP);
	g.word[0] = PVR71_MSG_DUMP;
	CHECK(pvr_recovery_message(&r, &g, 5) == PVR_DO_NOTHING && r.health == PVR_UP);
	/* one context's hang */
	g.word[0] = PVR71_MSG_RESET; g.word[2] = 7; g.word[6] = 1;
	CHECK(pvr_recovery_message(&r, &g, 100) == PVR_DO_MEND_ONE && r.context == 7 && !pvr_recovery_may_send(&r) && r.mends == 1);
	g.word[2] = 8;                          /* another in the same reset */
	CHECK(pvr_recovery_message(&r, &g, 101) == PVR_DO_MEND_ONE && r.context == 8 && r.mends == 1);
	g.word[6] = PVR71_MR_EVERYONE;
	CHECK(pvr_recovery_message(&r, &g, 101) == PVR_DO_MEND_ALL);
	CHECK(pvr_recovery_mended(&r, true, 1) == PVR_DO_NOTHING && pvr_recovery_may_send(&r) && pvr_recovery_mended(&r, false, 0) == PVR_DO_NOTHING && r.health == PVR_UP);
	/* again too soon: a restart */
	CHECK(pvr_recovery_message(&r, &g, 100 + PVR_MEND_AGAIN_MS - 1) == PVR_DO_RESTART && r.health == PVR_RESTARTING);
	CHECK(pvr_recovery_message(&r, &g, 101) == PVR_DO_NOTHING && pvr_recovery_restart(&r) == PVR_DO_NOTHING && !pvr_recovery_may_send(&r));
	CHECK(pvr_recovery_restarted(&r, true) == PVR_DO_NOTHING && r.generation == 2 && pvr_recovery_may_send(&r) && pvr_recovery_restarted(&r, false) == PVR_DO_NOTHING);
	/* the count starts again with the generation; later is not too soon */
	CHECK(pvr_recovery_message(&r, &g, 5000) == PVR_DO_MEND_ALL && pvr_recovery_mended(&r, true, 1) == PVR_DO_NOTHING);
	CHECK(pvr_recovery_message(&r, &g, 5000 + PVR_MEND_AGAIN_MS) == PVR_DO_MEND_ALL && r.mends == 3);
	/* mended, it says, but it does not answer, or its own word says otherwise */
	CHECK(pvr_recovery_mended(&r, false, 1) == PVR_DO_RESTART);
	(void)pvr_recovery_restarted(&r, true);
	for (uint32_t bit = 1; bit != 0; bit <<= 1) {
		const uint32_t bad = 0xca;
		CHECK(pvr_recovery_message(&r, &g, bit) == PVR_DO_MEND_ALL);
		CHECK(pvr_recovery_mended(&r, true, bit) == ((bit & bad) ? PVR_DO_RESTART : PVR_DO_NOTHING));
		if (bit & bad) CHECK(pvr_recovery_restarted(&r, true) == PVR_DO_NOTHING);
		r.mended = false;
	}
	/* what the firmware cannot be answered */
	{
		static const uint32_t ask[] = { PVR71_MSG_RESTART, PVR71_MSG_FW_FAULT, PVR71_MSG_LIST_GROW, PVR71_MSG_LIST_REBUILD, PVR71_MSG_ZS_BACK, PVR71_MSG_ZS_UNBACK, PVR71_MSG_CLOCK, 0, 0x12345678 };
		for (unsigned i = 0; i < sizeof(ask) / sizeof(ask[0]); i++) {
			g.word[0] = ask[i];
			CHECK(pvr_recovery_message(&r, &g, 0) == PVR_DO_RESTART && pvr_recovery_restarted(&r, true) == PVR_DO_NOTHING);
		}
	}
	/* once, and no second try */
	CHECK(pvr_recovery_restart(&r) == PVR_DO_RESTART && pvr_recovery_restarted(&r, false) == PVR_DO_GIVE_UP && r.health == PVR_LOST);
	CHECK(pvr_recovery_restart(&r) == PVR_DO_NOTHING && pvr_recovery_message(&r, &g, 0) == PVR_DO_NOTHING && pvr_recovery_mend(&r, true, 0, 1u << 30) == PVR_DO_NOTHING && r.health == PVR_LOST && !pvr_recovery_may_send(&r));
}

int
main(void)
{
	mem = malloc(PVR71_RAW_SIZE);
	test_bytes();
	test_wrap();
	test_pixels();
	test_limits();
	test_waits();
	test_kill();
	test_messages();
	test_recovery();
	free(mem);
	printf("pvr_queue_test: %d checks, %d failed\n", checks, failed);
	return failed != 0;
}
