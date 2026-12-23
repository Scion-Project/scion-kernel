// SPDX-License-Identifier: MIT-0
/*
 * What a program may ask of the Pixel 10's modem (hakios.s5400_user.h), what waits for it and for the modem (hakios.cell_talk.h),
 * and how the driver's own conversation follows a program's (hakios.s5400_ril.h). Part of tools/modem/s5400-codec-test.sh.
 */
#include "check.h"
#include "hakios.cell_talk.h"
#include "hakios.s5400_user.h"

static uint8_t m[CELL_TALK_MOST + 1];

static const uint8_t *
question(uint32_t what, uint32_t n, uint32_t token)
{
	memset(m, 0, sizeof(m));
	m[2] = (uint8_t)what;
	m[3] = (uint8_t)(what >> 8);
	m[4] = (uint8_t)n;
	m[5] = (uint8_t)(n >> 8);
	put32(m + 6, token);
	return m;
}

static void
may(void)
{
	static const uint16_t list[] = { 0x0000, 0x0001, 0x0004, 0x0008, 0x0100, 0x0102, 0x0108, 0x0200, 0x0201, 0x0600, 0x0602, 0x0603, 0x0613, 0x0625,
		0x0700, 0x0701, 0x0702, 0x0710, 0x0748, 0x0801, 0x0900, 0x0a00, 0x0d00, 0x0d02, 0x0d03, 0x0d07, 0x0d08, 0x0d0a, 0x0d1b, 0x0d1d, 0x0d39 };
	uint32_t right = 0, wrong = 0;

	for (uint32_t what = 0; what < 0x10000; what++) {
		bool there = false;

		for (uint32_t i = 0; i < sizeof(list) / 2; i++) {
			there |= list[i] == what;
		}
		if (what != 0x0800) {
			right += there && s5400_user_may(question(what, 20, 0x40000001), 20, false);
			wrong += !there && s5400_user_may(question(what, 20, 0x40000001), 20, true);
		}
	}
	CHECK(right == sizeof(list) / 2 && wrong == 0, "the list, and nothing that is not on it");
	/* the radio */
	question(0x0800, 18, 0x40000001);
	m[12] = 2;
	CHECK(s5400_user_may(m, 18, true) && !s5400_user_may(m, 18, false), "the radio on, with the owner's leave only");
	m[16] = 1;
	CHECK(!s5400_user_may(m, 18, true), "not for an emergency call");
	m[16] = 0;
	m[17] = 1;
	CHECK(!s5400_user_may(m, 18, true), "nor so");
	m[17] = 0;
	m[12] = 1;
	CHECK(s5400_user_may(m, 18, false), "off, always");
	m[12] = 3;
	CHECK(!s5400_user_may(m, 18, true), "nor anything else");
	m[12] = 2;
	m[4] = 20;
	CHECK(!s5400_user_may(m, 20, true), "nor in another form");
	/* its head */
	CHECK(!s5400_user_may(question(0x0200, 12, 0x3fffffff), 12, true), "a number of the driver's own");
	CHECK(!s5400_user_may(question(0x0200, 13, 0x40000001), 12, true) && !s5400_user_may(question(0x0200, 12, 0x40000001), 13, true), "another length than it says");
	CHECK(s5400_user_may(question(0x0100, 983, 0x40000001), 983, true) && !s5400_user_may(question(0x0100, 984, 0x40000001), 984, true), "too long");
	question(0x0200, 12, 0x40000001);
	for (uint32_t i = 0; i < 4; i++) {
		static const uint8_t at[4] = { 0, 1, 10, 11 };

		m[at[i]] = 1;
		CHECK(!s5400_user_may(m, 12, true), "something in its head that no question has");
		m[at[i]] = 0;
	}
	for (uint32_t n = 0; n < 12; n++) {
		uint8_t *cut = malloc(n + 1);

		memset(cut, 0, n + 1);
		CHECK(!s5400_user_may(cut, n, true), "cut short");
		free(cut);
	}
}

static struct cell_talk t;
static uint8_t out[CELL_TALK_MOST];

static uint32_t
reads(void)
{
	memset(out, 0xEE, sizeof(out));
	return cell_ring_take(&t.from, out, sizeof(out));
}

static bool
reads_mark(uint8_t here)
{
	return reads() == 8 && out[0] == 0xff && out[1] == here && out[4] == 8;
}

static bool
empty(const struct cell_ring *r)
{
	uint8_t any = 0;

	for (uint32_t i = 0; i < r->size; i++) {
		any |= r->bytes[i];
	}
	return r->used == 0 && any == 0;
}

static void
talks(void)
{
	uint32_t n, got = 0, marks = 0;

	t.from = (struct cell_ring){ .bytes = calloc(1, 9000), .size = 9000 };
	t.to = (struct cell_ring){ .bytes = calloc(1, 5000), .size = 5000 };
	CHECK(!cell_talk_heard(&t, m, 20) && !cell_talk_here(&t, true) && t.from.used == 0, "nothing is kept for nobody");
	CHECK(cell_talk_open(&t) && !cell_talk_open(&t), "one program at a time");
	CHECK(reads_mark(1) && reads() == 0, "whether it is there comes first");
	/* lengths around every place the ring can turn */
	for (uint32_t i = 0; i < 3000; i++) {
		n = 1 + rnd() % 3000;
		for (uint32_t k = 0; k < n; k++) {
			m[k] = (uint8_t)(rnd() | 1);
		}
		CHECK(cell_talk_heard(&t, m, n) && cell_talk_heard(&t, m, 1), "kept");
		CHECK(cell_ring_next(&t.from) == n && cell_ring_take(&t.from, out, n - 1) == 0, "one that does not fit stays");
		CHECK(reads() == n && memcmp(out, m, n) == 0 && reads() == 1, "whole, and in order");
	}
	CHECK(empty(&t.from), "and wiped");
	/* nobody reads */
	memset(m, 0x77, sizeof(m));
	for (uint32_t i = 0; i < 10; i++) {
		m[0] = (uint8_t)i;
		(void)cell_talk_heard(&t, m, 2000);
	}
	while ((n = reads()) != 0) {
		marks += n == 8 && out[0] == 0xff && out[1] == 1;
		if (got++ == 0) {
			CHECK(marks == 1, "a gap begins with \"it is there\"");
		}
	}
	CHECK(marks == 1 && got >= 2 && t.lost == 2, "thrown away, counted, and said once in what is left");
	CHECK(!cell_talk_heard(&t, m, CELL_TALK_MOST + 1) && t.lost == 3 && t.from.used == 0 && cell_talk_heard(&t, m, CELL_TALK_MOST) && reads() == CELL_TALK_MOST, "too long");
	/* gone: what was asked before is not asked of the next one */
	CHECK(cell_ring_put(&t.to, m, 100) && cell_talk_here(&t, false) && empty(&t.to), "its questions go with it");
	CHECK(!cell_talk_here(&t, false) && reads_mark(0) && reads() == 0, "gone, said once");
	CHECK(!cell_talk_heard(&t, m, 20) && t.from.used == 0, "nothing from one that is gone");
	CHECK(cell_talk_here(&t, true) && cell_ring_put(&t.to, m, 100) && cell_talk_here(&t, true) && empty(&t.to) && reads_mark(1) && reads_mark(1), "twice: it began anew");
	/* the mark has room, whatever waits */
	CHECK(cell_talk_heard(&t, m, 4096) && cell_talk_heard(&t, m, 4096) && cell_talk_heard(&t, m, 9000 - 3 * 2 - 2 * 4096 - 4), "full but for four bytes");
	CHECK(t.from.size - t.from.used == 4 && !cell_ring_put(&t.from, m, 3) && !cell_ring_put(&t.from, m, 4), "no more than there is room for, its length counted");
	CHECK(cell_talk_here(&t, false) && reads_mark(0) && reads() == 0, "the mark instead");
	CHECK(cell_talk_here(&t, true) && cell_talk_heard(&t, m, 40) && cell_ring_put(&t.to, m, 40), "(more)");
	cell_talk_close(&t);
	CHECK(empty(&t.from) && empty(&t.to) && cell_talk_open(&t) && reads_mark(1) && reads() == 0, "the next program finds nothing of the last one's");
	free(t.from.bytes);
	free(t.to.bytes);
}

/* the driver's own conversation beside a program's */
static void
follows(void)
{
	struct s5400_ril r = { .may_radio = true, .follows = true };
	uint8_t q[S5400_RIL_MOST], packet[32] = { 1, 0, 0x01, 0x07, 32, 0, 1, 0, 0, 0x40, 0, 0, 1, 0, 4, 14 };
	uint8_t item[12 + 0x84] = { 1, 0, 0x00, 0x06, 12 + 0x84, 0, 2, 0, 0, 0x40, 0, 0, 0, 0, 1, 2, 1, 192, 0, 2, 9 };

	CHECK(s5400_ril_heard(&r, (const uint8_t[]){ 2, 0, 3, 8, 8, 0, 0, 0 }, 8, 1000) && r.ready, "ready");
	r.want |= S5400_WANT_RADIO_OFF | S5400_WANT_NETWORK | S5400_WANT_CONTEXT | S5400_WANT_SIM;
	CHECK(s5400_ril_say(&r, 1000, q) == 18 && q[2] == 0 && q[3] == 8 && q[12] == 1, "\"off\" is still said here, and first");
	CHECK(s5400_ril_heard(&r, (const uint8_t[]){ 1, 0, 0, 8, 12, 0, 1, 0, 0, 0, 0, 0 }, 12, 1000), "(answered)");
	CHECK(s5400_ril_say(&r, 1000, q) == 13 && q[2] == 1 && q[3] == 9, "the version");
	CHECK(s5400_ril_heard(&r, packet, 32, 1000) && r.registered == 1 && r.tech == 14 && r.waiting == 0x0901, "a program's answer is read, the own one still waited for");
	CHECK(s5400_ril_heard(&r, item, sizeof(item), 1000) && r.context && r.ip4[3] == 9, "its context");
	packet[9] = 0x3f;
	packet[12] = 5;
	CHECK(!s5400_ril_heard(&r, packet, 32, 1000) && r.registered == 1, "a number of nobody's");
	CHECK(s5400_ril_heard(&r, (const uint8_t[]){ 1, 0, 1, 9, 12, 0, 2, 0, 0, 0, 0, 0 }, 12, 1000) && s5400_ril_say(&r, 90000, q) == 0, "and nothing else is asked");
	s5400_ril_restart(&r);
	CHECK(r.follows && !r.ready, "that stays when the modem starts anew");
	packet[9] = 0x40;
	r.follows = false;
	CHECK(!s5400_ril_heard(&r, packet, 32, 1000), "without a program its numbers are nobody's");
}

int
main(void)
{
	may();
	talks();
	follows();
	return report("user");
}
