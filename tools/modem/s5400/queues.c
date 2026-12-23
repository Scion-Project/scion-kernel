// SPDX-License-Identifier: MIT-0
/*
 * The Pixel's frames in a byte queue (hakios.sit.h) and its packet rings (hakios.pktproc.h), the modem's side played here from
 * the layouts those headers' heads give. Part of tools/modem/s5400-codec-test.sh.
 */
#include "check.h"
#include "hakios.sit.h"
#include "hakios.pktproc.h"

#define SIZE    0x6000u
#define BUF     64u

static uint8_t frame[SIT_FRAME_MOST], scratch[SIT_FRAME_MOST];

static struct sipc_q
queue(void)
{
	uint8_t *mem = calloc(1, BUF + SIZE);           /* exactly that: the sanitizer sees a byte past it */

	return (struct sipc_q){ mem, 8, 12, BUF, SIZE };
}

static void
one_frame(void)
{
	static const uint8_t want[] = { 0xcd, 0xab, 1, 0, 0, 0xc0, 15, 0, 0xf5, 1, 0, 0, 'a', 'b', 'c', 0 };
	struct sipc_q q = queue();
	struct sit_tx tx = { 0 };
	struct sit_head h;

	CHECK(sit_send(&tx, &q, 0xf5, (const uint8_t *)"abc", 3, false, scratch, NULL), "a message of three bytes goes");
	CHECK(sipc_mem_rd32(q.mem, q.head) == 16 && memcmp(q.mem + BUF, want, 16) == 0, "its frame is the one the layout says, padded to 8");
	CHECK(sit_send(&tx, &q, 0x29, (const uint8_t *)"abcd", 4, false, scratch, NULL) && q.mem[BUF + 18] == 2 && q.mem[BUF + 25] == 1,
	    "the next has the next number, and its own channel's first");
	CHECK(sit_take(&q, frame, &h) == SIT_FRAME_READ && h.channel == 0xf5 && h.length == 3 && h.left == 0 && h.part == SIT_ONE &&
	    memcmp(frame + SIT_HEAD, "abc", 3) == 0, "read back");
	CHECK(sit_take(&q, frame, &h) == SIT_FRAME_READ && h.channel == 0x29 && h.length == 4, "and the next");
	CHECK(sit_take(&q, frame, &h) == SIT_NOTHING, "then nothing");
	CHECK(sit_send(&tx, &q, 1, NULL, 0, false, scratch, NULL) && sit_take(&q, frame, &h) == SIT_FRAME_READ && h.length == 0, "an empty one");
	CHECK(sit_send(&tx, &q, 1, (const uint8_t *)"abcde", 5, false, scratch, NULL) && sipc_mem_rd32(q.mem, q.head) == 32 + 16 + 24, "17 bytes take 24");
	free(q.mem);
}

static void
long_messages(void)
{
	static uint8_t data[20000], back[20000];
	struct sipc_q q = queue();
	struct sit_tx tx = { 0 };
	struct sit_head h;
	struct sit_join j = { .data = back, .most = sizeof(back) };

	for (uint32_t i = 0; i < sizeof(data); i++) {
		data[i] = (uint8_t)rnd();
	}
	for (uint32_t round = 0; round < 400; round++) {
		uint32_t n = round < 6 ? 2035 + round : rnd() % sizeof(data), frames = 0, left = 0;
		bool whole = false;

		CHECK(sit_send(&tx, &q, 0xb5, data, n, false, scratch, NULL), "a long message fits an empty queue");
		while (!whole && sit_take(&q, frame, &h) == SIT_FRAME_READ) {
			CHECK(h.length <= SIT_DATA && (frames == 0 || h.left == left - 1), "its frames count down");
			left = h.left;
			frames++;
			whole = sit_joined(&j, &h, frame + SIT_HEAD);
			CHECK(whole == (h.left == 0), "whole with the last one, not before");
		}
		CHECK(whole && j.length == n && memcmp(back, data, n) == 0 && frames == (n == 0 ? 1 : (n + SIT_DATA - 1) / SIT_DATA), "all of it back");
		if (failed > 20) {
			break;
		}
	}
	CHECK(j.broken == 0, "none dropped");
	/* room: all of a message or nothing */
	{
		uint32_t before = sipc_mem_rd32(q.mem, q.head), sent = 0;

		for (; sit_send(&tx, &q, 1, data, 5000, false, scratch, NULL); before = sipc_mem_rd32(q.mem, q.head)) {
			sent++;
		}
		CHECK(sent == 4 && sipc_mem_rd32(q.mem, q.head) == before,
		    "no room for all of its frames: none is written");
	}
	free(q.mem);
}

/* the download's messages are one frame each, however long */
static void
whole_frames(void)
{
	static uint8_t data[0x10000], mem[0x200000 + BUF];
	struct sipc_q q = { mem, 8, 12, BUF, 0x200000 };
	struct sit_tx tx = { 0 };
	struct sit_head h;

	data[0xc00b] = 7;
	CHECK(sit_send(&tx, &q, 0xf1, data, 0xc00c, true, scratch, NULL) && sipc_mem_rd32(mem, 8) == 0xc018, "0xc000 bytes and their head in one frame");
	CHECK(mem[BUF + 4] == 0 && mem[BUF + 5] == 0xc0 && mem[BUF + 6] == 0x18 && mem[BUF + 7] == 0xc0, "which says so");
	CHECK(sit_take(&q, frame, &h) == SIT_FRAME_READ && h.length == 0xc00c && frame[SIT_HEAD + 0xc00b] == 7, "and comes back whole");
	CHECK(!sit_send(&tx, &q, 0xf1, data, 0x10000 - SIT_HEAD, true, scratch, NULL), "one longer than its length word can say is refused");
	CHECK(sit_send(&tx, &q, 0xf1, data, 0xffff - SIT_HEAD, true, scratch, NULL) && sit_take(&q, frame, &h) == SIT_FRAME_READ, "the longest");
}

/* the other side's words and bytes, bent */
static void
hostile(void)
{
	struct sipc_q q = queue();
	struct sit_tx tx = { 0 };
	struct sit_head h;
	uint8_t small[64];
	struct sit_join j = { .data = small, .most = sizeof(small) };

	CHECK(sit_send(&tx, &q, 1, (const uint8_t *)"abc", 3, false, scratch, NULL), "sent");
	q.mem[BUF] ^= 1;
	CHECK(sit_take(&q, frame, &h) == SIT_LOST && sit_take(&q, frame, &h) == SIT_NOTHING, "no head where one should be: the queue is emptied");
	CHECK(sit_send(&tx, &q, 1, (const uint8_t *)"abc", 3, false, scratch, NULL), "sent");
	q.mem[BUF + 16 + 7] = 0x70;
	CHECK(sit_take(&q, frame, &h) == SIT_LOST && sit_take(&q, frame, &h) == SIT_NOTHING, "a length past what is there");
	CHECK(sit_send(&tx, &q, 1, (const uint8_t *)"abc", 3, false, scratch, NULL), "sent");
	q.mem[BUF + 32 + 6] = 11;
	CHECK(sit_take(&q, frame, &h) == SIT_LOST, "a length shorter than its head");
	sipc_mem_wr32(q.mem, q.head, SIZE);
	CHECK(sit_take(&q, frame, &h) == SIT_LOST && !sit_send(&tx, &q, 1, small, 3, false, scratch, NULL), "a head outside");
	sipc_mem_wr32(q.mem, q.head, 0);
	sipc_mem_wr32(q.mem, q.tail, 0);
	for (uint32_t i = 0; i < 200000; i++) {
		uint32_t n = rnd() % 32;

		for (uint32_t k = 0; k < 6; k++) {
			q.mem[rnd() % 128] = (uint8_t)rnd();
		}
		if (rnd() & 1) {
			sipc_mem_wr32(q.mem, q.head, rnd() % (SIZE + 64));
			sipc_mem_wr32(q.mem, q.tail, rnd() % 128);
			put32(q.mem + BUF + sipc_mem_rd32(q.mem, q.tail), 0xabcd);
			put32(q.mem + BUF + sipc_mem_rd32(q.mem, q.tail) + 4, rnd());
		} else {
			(void)sit_send(&tx, &q, (uint8_t)n, small, n, false, scratch, NULL);
		}
		if (sit_take(&q, frame, &h) == SIT_FRAME_READ && h.length <= sizeof(frame) - SIT_HEAD) {
			(void)sit_joined(&j, &h, frame + SIT_HEAD);
		}
	}
	free(q.mem);
	/* a message whose middle does not belong to it; one too long for its place, whose rest is no message of its own */
	j = (struct sit_join){ .data = small, .most = sizeof(small) };
	CHECK(!sit_joined(&j, &(struct sit_head){ 1, 0x81, 1, 40 }, frame) && !sit_joined(&j, &(struct sit_head){ 1, 0x82, 1, 8 }, frame) && j.broken == 1,
	    "another message's frame begins anew");
	CHECK(sit_joined(&j, &(struct sit_head){ 0, 0x42, 1, 8 }, frame) && j.length == 16, "and is whole with its own last one");
	CHECK(!sit_joined(&j, &(struct sit_head){ 2, 0x83, 1, 60 }, frame) && !sit_joined(&j, &(struct sit_head){ 1, 0x83, 1, 60 }, frame) &&
	    !sit_joined(&j, &(struct sit_head){ 0, 0x43, 1, 4 }, frame) && j.broken == 2, "too long: dropped, its last frame too");
	CHECK(sit_joined(&j, &(struct sit_head){ 0, 0xc0, 1, 4 }, frame) && j.length == 4, "the next message is a message again");
}

static const struct pkt_layout down = { .info = 0, .desc = 0x100, .desc_size = 0x200, .buffers = 0x400, .buffers_size = 0x2000, .queues = 2,
	.stride = { 0x400, 0x200 }, .largest = 0x3f0, .cp_base = 0x20000000 };
static const struct pkt_layout up = { .info = 0x2400, .desc = 0x2500, .desc_size = 0x400, .buffers = 0x2a00, .buffers_size = 0x2000, .queues = 2,
	.stride = { 0x400, 0x800 }, .largest = 0x800, .cp_base = 0x20000000 };
#define REGION 0x4a00u

/* the modem's half of the way down: a packet into the buffer whose descriptor `rear` names */
static void
modem_puts(uint8_t *mem, uint32_t queue_at, uint8_t channel, uint8_t fill, uint32_t n, uint8_t status)
{
	uint32_t rear = le32(mem + queue_at + PKT_Q_REAR), count = le32(mem + queue_at + PKT_Q_COUNT);
	uint8_t *d = mem + (le32(mem + queue_at + PKT_Q_DESC) - down.cp_base) + rear * 16;
	uint32_t at = le32(d) - down.cp_base;

	CHECK((d[5] & 0x80) == (rear == 0 ? 0x80 : 0) && (d[5] & 8) == (rear == count - 1 ? 8 : 0) && (d[4] & 15) == 0, "the ring's first and last are marked");
	memset(mem + at, fill, n <= 0x200 ? n : 0);
	d[6] = status;
	d[8] = (uint8_t)n;
	d[9] = (uint8_t)(n >> 8);
	d[14] = channel;
	put32(mem + queue_at + PKT_Q_REAR, rear + 1 == count ? 0 : rear + 1);
}

static void
rings_down(void)
{
	uint8_t *mem = calloc(1, REGION);
	struct pkt_ring r[PKT_QUEUES];
	struct pkt_layout bad = down;
	uint32_t at, n;
	uint8_t channel;

	CHECK(pkt_down_init(mem, &down, r), "the rings fit");
	CHECK(le32(mem) == (2u | 1u << 4 | 1u << 6 | 0x3f0u << 8), "the first word: queues, mode, more than one, the largest packet");
	CHECK(r[0].count == 4 && r[1].count == 8 && r[1].desc == 0x140 && r[1].buffers == 0x1400, "descriptors queue after queue, the buffers halved");
	CHECK(le32(mem + 24 + PKT_Q_DESC) == 0x20000140 && le32(mem + 24 + PKT_Q_BUFFERS) == 0x20001400 && le32(mem + 24 + PKT_Q_FORE) == 7,
	    "the second queue's words are the modem's addresses, every buffer but one given");
	CHECK(!pkt_down_next(&r[0], &channel, &at, &n), "nothing yet");
	for (uint32_t i = 0; i < 50; i++) {
		modem_puts(mem, 4, 0xb5, (uint8_t)i, 100 + i, 0);
		CHECK(pkt_down_next(&r[0], &channel, &at, &n) && channel == 0xb5 && n == 100 + i && at == 0x400 + i % 4 * 0x400 && mem[at + n - 1] == (uint8_t)i,
		    "a packet");
		mem[r[0].desc + (i % 4) * 16] ^= 0xff;  /* (the modem has written over the address: it is given back right) */
		pkt_down_done(&r[0], down.cp_base, NULL);
		CHECK(le32(mem + 4 + PKT_Q_FORE) == i % 4 && le32(mem + r[0].desc + (i % 4) * 16) == 0x20000400 + i % 4 * 0x400, "its buffer given back");
		CHECK(!pkt_down_next(&r[0], &channel, &at, &n), "then none");
	}
	modem_puts(mem, 24, 1, 0, 0x201, 0);
	CHECK(pkt_down_next(&r[1], &channel, &at, &n) && n == 0 && r[1].bad == 1, "a packet longer than its buffer is dropped");
	pkt_down_done(&r[1], down.cp_base, NULL);
	modem_puts(mem, 24, 1, 0, 9, 4);
	CHECK(pkt_down_next(&r[1], &channel, &at, &n) && n == 0 && r[1].bad == 2, "one with a wrong checksum too");
	pkt_down_done(&r[1], down.cp_base, NULL);
	put32(mem + 24 + PKT_Q_REAR, 8);
	CHECK(!pkt_down_next(&r[1], &channel, &at, &n) && r[1].stopped, "a word past the ring stops the queue");
	put32(mem + 24 + PKT_Q_REAR, 5);
	CHECK(!pkt_down_next(&r[1], &channel, &at, &n), "for good");
	bad.desc_size = 0xbf;
	CHECK(!pkt_down_init(mem, &bad, r), "descriptors that do not fit their place");
	bad = down;
	bad.queues = 5;
	CHECK(!pkt_down_init(mem, &bad, r), "more queues than there are");
	free(mem);
}

static void
rings_up(void)
{
	static uint8_t packet[0x800];
	uint8_t *mem = calloc(1, REGION);
	struct pkt_ring r[PKT_QUEUES];
	uint32_t sent = 0;

	memset(packet, 0x45, sizeof(packet));
	CHECK(pkt_up_init(mem, &up, r) && r[0].count == 4 && r[1].count == 2, "the rings fit");
	CHECK(le32(mem + 0x2400) == (2u | 0x800u << 8) && le32(mem + 0x2404) == 0 && le32(mem + 0x2408 + 20) == 0x20002580, "their words");
	while (pkt_up_send(&r[0], up.cp_base, 0xb6, packet, 700, NULL)) {
		sent++;
	}
	CHECK(sent == 3 && le32(mem + 0x2408 + PKT_Q_FORE) == 3, "one place stays free");
	CHECK(le32(mem + 0x2520) == 776 && le32(mem + 0x2524) == 776 && le32(mem + 0x2528) == 0x20002e00 && le32(mem + 0x2530) == 1 &&
	    le32(mem + 0x2534) == 0xb600 && mem[0x2e00] == 0x45 && mem[0x2e00 + 699] == 0x45, "a packet's descriptor and bytes");
	put32(mem + 0x2408 + PKT_Q_REAR, 2);
	CHECK(pkt_up_send(&r[0], up.cp_base, 0xb6, packet, 1, NULL) && le32(mem + 0x2408 + PKT_Q_FORE) == 0, "room again, and around the end");
	CHECK(!pkt_up_send(&r[0], up.cp_base, 0xb6, packet, 0x400 - 75, NULL) && pkt_up_send(&r[0], up.cp_base, 0xb6, packet, 0x400 - 76, NULL),
	    "the modem's 76 bytes have to fit too");
	CHECK(!pkt_up_send(&r[1], up.cp_base, 0xb6, packet, 0, NULL), "no empty packet");
	put32(mem + 0x2408 + 20 + PKT_Q_REAR, 9);
	CHECK(!pkt_up_send(&r[1], up.cp_base, 0xb6, packet, 9, NULL) && r[1].stopped, "a word past the ring stops the queue");
	free(mem);
}

int
main(void)
{
	one_frame();
	long_messages();
	whole_frames();
	hostile();
	rings_down();
	rings_up();
	return report("queues");
}
