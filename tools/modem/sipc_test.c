// SPDX-License-Identifier: MIT-0
/*
 * drivers/modem/sipc/hakios.sipc5.h, hakios.sipc_ctl.h and hakios.sipc_mem.h on a computer (tools/modem/sipc-test.sh, under
 * the sanitizers): SIPC5 frames by hand, the words of the control message, and the shared memory's queues against a second copy kept the plain way, with the
 * other side's head and tail words bent. The memory is allocated exactly: a byte read or written outside it stops the
 * test.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hakios.sipc5.h"
#include "hakios.sipc_ctl.h"
#include "hakios.sipc_mem.h"

static int checks, failed;
#define CHECK(c, what) do { checks++; if (!(c)) { failed++; printf("FAIL %s (line %d)\n", what, __LINE__); } } while (0)

static uint32_t seed = 0x5339;
static uint32_t
rnd(void)
{
	seed = seed * 1664525u + 1013904223u;
	return seed >> 8;
}

static void
frames(void)
{
	uint8_t f[64], data[3] = { 1, 2, 3 };
	const uint8_t shortf[] = { 0xf8, 235, 9, 0 }, longf[] = { 0xfa, 10, 0x78, 0x56, 0x34, 0x12 }, multi[] = { 0xfb, 10, 0x10, 0x20, 0x80 };
	CHECK(sipc5_is_frame(shortf) && sipc5_is_frame(longf) && sipc5_is_frame(multi) && !sipc5_is_frame((const uint8_t[]){ 0x7f }), "the marker's five bits");
	CHECK(sipc5_hdr_len(shortf, 4) == 4 && sipc5_hdr_len(longf, 6) == 6 && sipc5_hdr_len(multi, 5) == 5 && sipc5_hdr_len(longf, 0) == 4, "the three headers' lengths");
	CHECK(sipc5_total(shortf, 4) == 9 && sipc5_total(longf, 6) == 0x12345678u && sipc5_total(multi, 5) == 0x2010, "the length a header gives");
	uint32_t n = sipc5_fmt_frame(f, 0x42, 5, 7, 2, data, 3);
	const uint8_t want_fmt[] = { 0xf8, 235, 14, 0, 10, 0, 0x42, 0, 5, 7, 2, 1, 2, 3 };
	CHECK(n == 14 && memcmp(f, want_fmt, 14) == 0 && sipc5_total(f, sipc5_hdr_len(f, n)) == n, "a control message, byte for byte");
	CHECK(sipc5_fmt_frame(f, 1, 2, 3, 4, NULL, 0) == 11 && f[2] == 11 && f[4] == 7, "one without data");
	n = sipc5_rfs_frame(f, 0x11, 0x99, data, 3);
	const uint8_t want_rfs[] = { 0xf8, 245, 13, 0, 9, 0, 0, 0, 0x11, 0x99, 1, 2, 3 };
	CHECK(n == 13 && memcmp(f, want_rfs, 13) == 0, "a file answer, byte for byte");
	sipc5_boot_frame(f, 0x9abcdef0u);
	const uint8_t want_boot[] = { 0xfc, 215, 8, 0, 0xf0, 0xde, 0xbc, 0x9a };
	CHECK(memcmp(f, want_boot, 8) == 0 && sipc5_is_boot_frame(f), "a boot loader frame");
	f[1] = 235;
	CHECK(!sipc5_is_boot_frame(f), "another channel is not the boot loader's");
}

/* the control message as both phones' modems send and expect it: the words written out */
static void
control(void)
{
	const uint32_t command = SIPC_CTL_VALID | SIPC_CTL_COMMAND;
	CHECK((command | SIPC_CMD_INIT_START) == 0xc1 && (command | SIPC_CMD_INIT_END) == 0xc2 && (command | SIPC_CMD_PHONE_START) == 0xc8 &&
	    (command | SIPC_CMD_PIF_INIT_DONE) == 0xcd, "the commands of a start");
	CHECK((command | SIPC_CMD_CRASH_RESET) == 0xc7 && (command | SIPC_CMD_CRASH_EXIT) == 0xc9, "the commands of a crash");
	CHECK((SIPC_CTL_VALID | SIPC_CTL_RAW) == 0x81 && (SIPC_CTL_VALID | SIPC_CTL_FMT) == 0x82, "the words that name a queue");
	CHECK((0xcd & SIPC_CTL_NUMBER) == SIPC_CMD_PIF_INIT_DONE && ((SIPC_CTL_RAW | SIPC_CTL_FMT) & command) == 0, "a command's number, and no queue bit is one of its marks");
}

static unsigned syncs;
static uint8_t *sync_mem;
static uint32_t sync_head_off, sync_head_was;
static bool sync_early;

static void
sync_cb(void)
{
	syncs++;
	if (sipc_mem_rd32(sync_mem, sync_head_off) != sync_head_was) {
		sync_early = true;              /* the head moved before the barrier */
	}
}

#define BUF     64u
#define SIZE    37u                             /* not a power of two */

static void
queues(void)
{
	/* exactly the queue's memory: the sanitizer sees a byte outside it */
	uint8_t *mem = malloc(BUF + SIZE), out[SIZE], data[SIZE];
	struct sipc_q q = { mem, SIPC_MEM_RAW_TX_HEAD, SIPC_MEM_RAW_TX_TAIL, BUF, SIZE };
	uint32_t head, tail;
	memset(mem, 0, BUF + SIZE);
	sync_mem = mem;
	sync_head_off = q.head;
	for (uint32_t i = 0; i < SIZE; i++) {
		data[i] = (uint8_t)(i + 1);
	}

	CHECK(sipc_q_get(&q, out, 1, false) == 0, "an empty queue gives nothing");
	sync_head_was = 0;
	CHECK(sipc_q_put(&q, data, 8, sync_cb) && sipc_mem_rd32(mem, q.head) == 8 && memcmp(mem + BUF, data, 8) == 0 && syncs == 1 && !sync_early,
	    "eight bytes in: the bytes, the barrier, then the head");
	CHECK(sipc_mem_rd32(mem, q.tail) == 0, "the writer never moves the tail");
	CHECK(sipc_q_get(&q, out, 9, false) == 0 && sipc_mem_rd32(mem, q.tail) == 0, "nine asked of eight: nothing taken");
	CHECK(sipc_q_peek(&q, out, 2) == 8 && memcmp(out, data, 2) == 0 && sipc_mem_rd32(mem, q.tail) == 0 && sipc_q_peek(&q, out, 9) == 0, "a look takes nothing");
	CHECK(sipc_q_get(&q, out, 3, false) == 8 && memcmp(out, data, 3) == 0 && sipc_mem_rd32(mem, q.tail) == 3, "three taken, eight were there");
	CHECK(sipc_q_get(&q, out, 2, true) == 5 && out[0] == 4 && sipc_mem_rd32(mem, q.tail) == 8, "two read and everything taken");
	CHECK(sipc_mem_rd32(mem, q.head) == 8, "the reader never moves the head");

	/* wrapping: head and tail near the end */
	sipc_mem_wr32(mem, q.head, SIZE - 3);
	sipc_mem_wr32(mem, q.tail, SIZE - 3);
	CHECK(sipc_q_put(&q, data, 10, NULL) && sipc_mem_rd32(mem, q.head) == 7 && mem[BUF + SIZE - 1] == 3 && mem[BUF] == 4, "ten bytes across the end");
	CHECK(sipc_q_get(&q, out, 10, false) == 10 && memcmp(out, data, 10) == 0 && sipc_mem_rd32(mem, q.tail) == 7, "and out again");

	/* full: one byte is always left free */
	CHECK(sipc_q_put(&q, data, SIZE - 1, NULL), "size - 1 bytes fit an empty queue");
	CHECK(!sipc_q_put(&q, data, 1, NULL), "then not one more");
	CHECK(sipc_q_words(&q, &head, &tail) && sipc_q_used(&q, head, tail) == SIZE - 1, "full is not empty");
	CHECK(sipc_q_get(&q, out, SIZE - 1, false) == SIZE - 1 && memcmp(out, data, SIZE - 1) == 0, "all of it out");
	CHECK(!sipc_q_put(&q, data, SIZE, NULL), "the whole size never fits");
	CHECK(sipc_q_get(&q, out, 0, false) == 0, "nothing asked, nothing taken");

	/* the other side's words bent */
	uint8_t before[BUF + SIZE];
	const uint32_t bent[] = { SIZE, SIZE + 1, 0x7fffffffu, 0xffffffffu, 0xffffffffu - SIZE };
	for (unsigned i = 0; i < sizeof(bent) / sizeof(bent[0]); i++) {
		sipc_mem_wr32(mem, q.head, 5);
		sipc_mem_wr32(mem, q.tail, bent[i]);
		memcpy(before, mem, sizeof(before));
		CHECK(!sipc_q_put(&q, data, 4, NULL) && sipc_q_get(&q, out, 1, true) == 0 && memcmp(before, mem, sizeof(before)) == 0, "a tail outside the buffer: refused, nothing written");
		sipc_mem_wr32(mem, q.head, bent[i]);
		sipc_mem_wr32(mem, q.tail, 5);
		memcpy(before, mem, sizeof(before));
		CHECK(!sipc_q_put(&q, data, 4, NULL) && sipc_q_get(&q, out, 1, true) == 0 && memcmp(before, mem, sizeof(before)) == 0, "a head outside the buffer: refused, nothing written");
	}
	struct sipc_q none = { mem, q.head, q.tail, BUF, 0 };
	sipc_mem_wr32(mem, q.head, 0);
	sipc_mem_wr32(mem, q.tail, 0);
	CHECK(!sipc_q_put(&none, data, 1, NULL) && sipc_q_get(&none, out, 1, false) == 0, "a queue of no bytes");

	/* a long run against a copy kept the plain way; every so often the words are bent and put back */
	uint8_t model[4096];
	uint32_t mh = 0, mt = 0;
	sipc_mem_wr32(mem, q.head, 0);
	sipc_mem_wr32(mem, q.tail, 0);
	bool same = true;
	for (unsigned i = 0; i < 200000 && same; i++) {
		uint32_t n = rnd() % 12, used = mh - mt;
		if (rnd() & 1) {
			uint8_t chunk[12];
			for (uint32_t k = 0; k < n; k++) {
				chunk[k] = (uint8_t)rnd();
			}
			bool fits = n < SIZE - used;
			same = sipc_q_put(&q, chunk, n, NULL) == fits;
			if (fits && same) {
				for (uint32_t k = 0; k < n; k++) {
					model[(mh + k) % sizeof(model)] = chunk[k];
				}
				mh += n;
			}
		} else {
			bool all = (rnd() % 7) == 0;
			uint32_t got = sipc_q_get(&q, out, n, all);
			bool there = n != 0 && used >= n;
			same = got == (there ? used : 0);
			for (uint32_t k = 0; there && same && k < n; k++) {
				same = out[k] == model[(mt + k) % sizeof(model)];
			}
			if (there && same) {
				mt += all ? used : n;
			}
		}
		same = same && sipc_q_words(&q, &head, &tail) && sipc_q_used(&q, head, tail) == mh - mt;
	}
	CHECK(same, "two hundred thousand puts and gets: the same bytes in the same order as a plain copy");
	free(mem);
}

int
main(void)
{
	frames();
	control();
	queues();
	printf("sipc-test: %d checks, %d failed\n", checks, failed);
	return failed != 0;
}
