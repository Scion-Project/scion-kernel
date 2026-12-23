// SPDX-License-Identifier: MIT-0
/*
 * drivers/soc/lga/gsa/hakios.gsa_msg.h and hakios.gsa_call.h on a computer (tools/lga-gsa-test.sh, under the sanitizers):
 * a model of the Tensor G5's security processor behind its mailbox block, with 16 key slots, which writes down every
 * message it is sent. Whatever is asked of the client about a key, the model may only ever have seen the commands 70, 71 and
 * 73, and only slot 14 may ever have changed; and the always-on core's firmware is the only other thing it is ever asked
 * about, at the one place in memory. The script then builds this against copies of the headers with one mistake in
 * each, and each must make it fail.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hakios.gsa_call.h"

static int checks, failed;
#define CHECK(c, what) do { checks++; if (!(c)) { failed++; printf("FAIL %s (line %d)\n", what, __LINE__); } } while (0)

static bool
IS(const char *why, const char *text)
{
	return why != NULL && strcmp(why, text) == 0;
}

#define BUFFER_PA       0x9a5bc6000ULL          /* above 4 GB, below 2^36 */
#define SLOTS           16
#define LONG_LENGTH     84                      /* made up: the real lengths are not known */
#define WRAPPED_LENGTH  100
#define POLLS           50

struct gsa {
	uint32_t config, status, outstanding, msg[GSA_MSG_WORDS];
	/* how it behaves */
	bool no_ack, no_answer, wrong_command, unreachable;
	uint32_t error, error_for, argc, length;        /* length: ~0 the true one */
	int late;                                       /* waits before the answer */
	/* what it saw */
	unsigned sent, foreign, slot_foreign, waits, unsynced, open_writes;
	uint32_t commands[128];
	unsigned loads;
	uint32_t load[GSA_MSG_WORDS];
	uint8_t slot[SLOTS][WRAPPED_LENGTH];
	bool filled[SLOTS];
	uint32_t answer[GSA_MSG_WORDS];
	int due;
	/* the buffer: what the client's caches hold, and the memory */
	uint8_t cache[GSA_BUFFER], memory[GSA_BUFFER];
};

static void
gsa_answer(struct gsa *k)
{
	memcpy(k->msg, k->answer, sizeof(k->msg));
	k->status |= MBA_STATUS_MSG;
}

static void
gsa_take(struct gsa *k)
{
	uint32_t *m = k->msg, cmd = m[0], length = m[5], error = 0, out = 0;

	k->commands[k->sent++ % 128] = cmd;
	k->outstanding = 1;
	if (k->no_ack) {
		return;
	}
	k->outstanding = 0;
	k->status |= MBA_STATUS_ACK;
	if (cmd == 90 || cmd == 0x1a7d0010) {
		memcpy(k->load, m, sizeof(k->load));
		k->loads++;
		memset(k->answer, 0, sizeof(k->answer));
		k->answer[0] = (k->wrong_command ? 34 : cmd) | 1u << 31;
		k->answer[1] = k->error;
		if (!k->no_answer) {
			gsa_answer(k);
		}
		return;
	}
	k->foreign += cmd != 70 && cmd != 71 && cmd != 73;
	k->unsynced += memcmp(k->cache, k->memory, GSA_BUFFER) != 0;
	if (m[1] != 5 || (((uint64_t)m[3] << 32) | m[2]) != BUFFER_PA || m[4] > GSA_BUFFER || length > m[4]) {
		error = 1;
	} else if (k->error != 0 && (k->error_for == 0 || k->error_for == cmd)) {
		error = k->error;
		if (k->error_for != 0 && cmd == 73) {
			k->error = 0;           /* the program refused, the erase after it not */
		}
	} else if (cmd == 70) {
		out = LONG_LENGTH;
		for (uint32_t i = 0; i < out && !k->unreachable; i++) {
			k->memory[i] = (uint8_t)(i * 7 + 1);
		}
	} else if (cmd == 71) {
		if (length != LONG_LENGTH || k->memory[1] != 8) {
			error = 2;
		} else {
			out = WRAPPED_LENGTH;
			for (uint32_t i = 0; i < out && !k->unreachable; i++) {
				k->memory[i] = (uint8_t)(i * 5 + 3);
			}
		}
	} else if (cmd == 73) {
		k->slot_foreign += m[6] != 14;
		if (length == 0) {
			k->filled[m[6] % SLOTS] = false;
		} else if (length != WRAPPED_LENGTH) {
			error = 2;
		} else {
			memcpy(k->slot[m[6] % SLOTS], k->memory, length);
			k->filled[m[6] % SLOTS] = true;
		}
	}
	memset(k->answer, 0, sizeof(k->answer));
	k->answer[0] = (k->wrong_command ? 34 : cmd) | 1u << 31;
	k->answer[1] = error;
	k->answer[2] = k->argc;
	k->answer[3] = k->length == ~0u ? out : k->length;
	if (k->no_answer) {
		return;
	}
	if (k->late > 0) {
		k->due = k->late;
	} else {
		gsa_answer(k);
	}
}

static uint32_t
blk_rd(void *ctx, uint32_t off)
{
	struct gsa *k = ctx;
	switch (off) {
	case MBA_CONFIG: return k->config;
	case MBA_STATUS: return k->status;
	case MBA_OUTSTANDING: return k->outstanding;
	default: return off >= MBA_MSG_V2 && off < MBA_MSG_V2 + 4 * GSA_MSG_WORDS ? k->msg[(off - MBA_MSG_V2) / 4] : 0;
	}
}

static void
blk_wr(void *ctx, uint32_t off, uint32_t v)
{
	struct gsa *k = ctx;
	k->open_writes++;
	if (off == MBA_CONFIG) {
		k->config = v;
	} else if (off == MBA_STATUS) {
		k->status &= ~v;
	} else if (off >= MBA_MSG_V2 && off < MBA_MSG_V2 + 4 * GSA_MSG_WORDS) {
		k->msg[(off - MBA_MSG_V2) / 4] = v;
	} else if (off == MBA_TRIGGER && v == 1) {
		gsa_take(k);
	}
}

static void
wait_us(void *ctx, uint32_t us)
{
	struct gsa *k = ctx;
	(void)us;
	k->waits++;
	if (k->due > 0 && --k->due == 0) {
		gsa_answer(k);
	}
}

static void
buffer_sync(void *ctx, void *buffer, uint32_t size, bool wrote)
{
	struct gsa *k = ctx;
	CHECK(buffer == k->cache && size == GSA_BUFFER, "the whole buffer");
	if (wrote) {
		memcpy(k->cache, k->memory, GSA_BUFFER);
	} else {
		memcpy(k->memory, k->cache, GSA_BUFFER);
	}
}

static void
make(struct gsa *k, struct gsa_client *c)
{
	memset(k, 0, sizeof(*k));
	memset(c, 0, sizeof(*c));
	k->argc = 1;
	k->length = ~0u;
	memset(k->cache, 0xaa, GSA_BUFFER);
	for (int i = 0; i < SLOTS; i++) {       /* Android's keys, or a boot loader's */
		memset(k->slot[i], 0xc0 + i, WRAPPED_LENGTH);
		k->filled[i] = i != 15;
	}
	c->box = (struct mba_q){ blk_rd, blk_wr, k, MBA_MSG_V2, GSA_MSG_WORDS, mba_q_slots(GSA_MSG_WORDS, GSA_MSG_WORDS), 0 };
	c->buffer = k->cache;
	c->buffer_pa = BUFFER_PA;
	c->sync = buffer_sync;
	c->wait_us = wait_us;
	c->ctx = k;
}

static bool
empty(const uint8_t *b, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		if (b[i] != 0) {
			return false;
		}
	}
	return true;
}

/* after anything at all: nothing foreign sent, the other slots as they were, no key left in the buffer */
static void
harmless(const struct gsa *k, const char *what)
{
	bool same = true;
	for (int i = 0; i < SLOTS; i++) {
		uint8_t was[WRAPPED_LENGTH];
		memset(was, 0xc0 + i, sizeof(was));
		if (i != 14) {
			same = same && memcmp(k->slot[i], was, sizeof(was)) == 0 && k->filled[i] == (i != 15);
		}
	}
	CHECK(same, what);
	CHECK(k->foreign == 0 && k->slot_foreign == 0, "only the three commands, only the one slot");
	CHECK(k->unsynced == 0, "the buffer in memory before the message is sent");
	CHECK(empty(k->cache, GSA_BUFFER) && empty(k->memory, GSA_BUFFER), "no key left in the buffer");
}

static void
msg_tests(void)
{
	uint32_t m[GSA_MSG_WORDS], bad[GSA_MSG_WORDS], length;
	const uint32_t in[3] = { 0, 84, 100 }, commands[3] = { 70, 71, 73 };

	/* by hand: 73, slot 14, 100 bytes */
	const uint32_t want[GSA_MSG_WORDS] = { 73, 5, 0xa5bc6000u, 9, 100, 100, 14 };
	gsa_message(m, GSA_CMD_SLOT_SET, BUFFER_PA, 100);
	CHECK(memcmp(m, want, sizeof(m)) == 0, "a key into slot 14, word for word");
	const uint32_t wrap[GSA_MSG_WORDS] = { 71, 5, 0xa5bc6000u, 9, 4096, 84, 0 };
	gsa_message(m, GSA_CMD_KEY_WRAP, BUFFER_PA, 84);
	CHECK(memcmp(m, wrap, sizeof(m)) == 0, "a key to wrap, word for word");

	for (uint32_t cmd = 0; cmd < 70000; cmd++) {
		uint32_t n = cmd == 70 || cmd == 73 ? 0 : 84;
		gsa_message(m, cmd, BUFFER_PA, n);
		CHECK((gsa_message_error(m, BUFFER_PA) == NULL) == (cmd == 70 || cmd == 71 || cmd == 73), "of all commands three pass");
	}
	gsa_message(m, 71, BUFFER_PA, 84);
	m[0] |= 1u << 31;
	CHECK(gsa_message_error(m, BUFFER_PA) != NULL, "an answer is not a command");
	for (int c = 0; c < 3; c++) {
		gsa_message(m, commands[c], BUFFER_PA, in[c]);
		CHECK(gsa_message_error(m, BUFFER_PA) == NULL, "each of the three as it is built");
		for (int w = 0; w < GSA_MSG_WORDS; w++) {
			for (int bit = 0; bit < 32; bit++) {
				bool fine = commands[c] == 71 && w == GSA_W_LENGTH && (84u ^ 1u << bit) <= 4096;
				memcpy(bad, m, sizeof(bad));
				bad[w] ^= 1u << bit;
				/* (71 with another command's bit is 70 with data, or 73 with no slot: both refused) */
				CHECK((gsa_message_error(bad, BUFFER_PA) == NULL) == fine, "one bit wrong, and it is not sent");
			}
		}
	}
	for (uint32_t slot = 0; slot < 64; slot++) {
		gsa_message(m, 73, BUFFER_PA, 100);
		m[GSA_W_OPTION] = slot;
		CHECK((gsa_message_error(m, BUFFER_PA) == NULL) == (slot == 14), "one slot passes");
		gsa_message(m, 73, BUFFER_PA, 0);
		m[GSA_W_OPTION] = slot;
		CHECK((gsa_message_error(m, BUFFER_PA) == NULL) == (slot == 14), "and one slot can be emptied");
	}
	const uint64_t addresses[] = { 0, BUFFER_PA + 16, 1ULL << 36, (1ULL << 36) + BUFFER_PA };
	for (size_t i = 0; i < sizeof(addresses) / sizeof(addresses[0]); i++) {
		gsa_message(m, 70, addresses[i], 0);
		CHECK(gsa_message_error(m, addresses[i]) != NULL, "no buffer, a crooked one, one out of reach");
	}
	gsa_message(m, 71, BUFFER_PA, 4096);
	CHECK(gsa_message_error(m, BUFFER_PA) == NULL, "a full buffer");
	gsa_message(m, 71, BUFFER_PA, 4097);
	CHECK(gsa_message_error(m, BUFFER_PA) != NULL, "more than the buffer");
	gsa_message(m, 73, BUFFER_PA, 4097);
	CHECK(gsa_message_error(m, BUFFER_PA) != NULL, "more than the buffer into the slot");

	uint32_t a[GSA_MSG_WORDS] = { 70 | 1u << 31, 0, 1, 4096 };
	CHECK(gsa_answer_error(a, 70, &length) == NULL && length == 4096, "an answer that fills the buffer");
	a[3] = 4097;
	CHECK(gsa_answer_error(a, 70, &length) != NULL && length == 0, "one that says it wrote more");
	a[3] = 0;
	CHECK(gsa_answer_error(a, 70, &length) != NULL, "one without a key");
	a[0] = 73 | 1u << 31;
	CHECK(gsa_answer_error(a, 73, &length) == NULL && length == 0, "the slot's answer has no data");
	a[3] = 1;
	CHECK(gsa_answer_error(a, 73, &length) != NULL, "and must not");
	a[0] = 70;
	a[3] = 84;
	CHECK(gsa_answer_error(a, 70, &length) != NULL, "a message without bit 31 is no answer");
	for (uint32_t e = 1; e < 300; e++) {
		a[0] = 70 | 1u << 31;
		a[1] = e;
		CHECK(gsa_answer_error(a, 70, &length) != NULL && length == 0, "every error is one");
	}
	CHECK(gsa_smmu_error(0, 0) == NULL && gsa_smmu_error(0x1c, 0) == NULL, "an SMMU that is off");
	CHECK(gsa_smmu_error(1, 0) != NULL && gsa_smmu_error(0x1d, 0) != NULL, "one that translates");
	CHECK(gsa_smmu_error(0, 1u << 20) != NULL, "one that stops everything");
}

static void
call_tests(void)
{
	static struct gsa k;
	struct gsa_client c;
	uint8_t key[256], wrapped[256], long_blob[GSA_BUFFER + 1];
	uint32_t n, w;

	memset(long_blob, 1, sizeof(long_blob));
	make(&k, &c);
	CHECK(gsa_key_make(&c, key, sizeof(key), &n, POLLS) != NULL && k.sent == 0, "nothing before the start");
	CHECK(gsa_start(&c) == NULL && k.sent == 0, "a start sends nothing");
	CHECK(gsa_key_make(&c, key, sizeof(key), &n, POLLS) == NULL && n == LONG_LENGTH && key[2] == 15, "a key made");
	harmless(&k, "a key made touches no slot");
	CHECK(k.filled[14] && k.slot[14][0] == 0xce, "slot 14 neither");
	CHECK(gsa_key_wrap(&c, key, n, wrapped, sizeof(wrapped), &w, POLLS) == NULL && w == WRAPPED_LENGTH && wrapped[1] == 8, "and wrapped");
	CHECK(gsa_slot_set(&c, wrapped, w, POLLS) == NULL && k.filled[14] && memcmp(k.slot[14], wrapped, w) == 0, "and put into slot 14");
	harmless(&k, "the other slots as they were");
	CHECK(gsa_slot_clear(&c, POLLS) == NULL && !k.filled[14], "and taken out");
	harmless(&k, "the other slots as they were, after an erase");
	CHECK(k.sent == 4 && k.commands[0] == 70 && k.commands[1] == 71 && k.commands[2] == 73 && k.commands[3] == 73, "four messages in all");

	/* what the client does not send */
	CHECK(gsa_slot_set(&c, wrapped, 0, POLLS) != NULL && gsa_key_wrap(&c, key, 0, wrapped, sizeof(wrapped), &w, POLLS) != NULL, "no key");
	CHECK(gsa_slot_set(&c, long_blob, GSA_BUFFER + 1, POLLS) != NULL, "too long a key");
	uint32_t sent = 4 + 1;                  /* (a refused key: the slot is emptied) */
	CHECK(k.sent == sent, "only the erase after it");
	for (uint32_t cmd = 0; cmd < 200; cmd++) {
		if (cmd != 70 && cmd != 71 && cmd != 73) {
			CHECK(gsa_command(&c, cmd, key, 16, wrapped, sizeof(wrapped), &w, POLLS) != NULL && w == 0, "another command refused");
		}
	}
	CHECK(k.sent == sent, "and never sent");
	CHECK(gsa_key_make(&c, key, sizeof(key), &n, POLLS) == NULL, "the client still works after refusing");
	harmless(&k, "after the refusals");
	CHECK(gsa_key_make(&c, key, LONG_LENGTH - 1, &n, POLLS) != NULL && n == 0, "a key longer than the room for it");
	harmless(&k, "after that");

	/* the GSA refuses the new key: the old one must not stay */
	make(&k, &c);
	(void)gsa_start(&c);
	k.error = 2;
	k.error_for = 73;
	CHECK(IS(gsa_slot_set(&c, wrapped, WRAPPED_LENGTH, POLLS), "the security processor: authentication failed"), "a refused key says so");
	CHECK(!k.filled[14], "and the slot is empty, not with the key before");
	harmless(&k, "a refused key");
	k.error = 3;
	k.error_for = 0;
	n = 7;
	memset(key, 0x55, sizeof(key));
	CHECK(gsa_key_make(&c, key, sizeof(key), &n, POLLS) != NULL && n == 0 && key[0] == 0x55, "busy: no key, nothing written");
	harmless(&k, "after busy");
	k.error = 0;
	CHECK(gsa_key_make(&c, key, sizeof(key), &n, POLLS) == NULL, "an error it reports does not end the client");

	/* it says done and wrote nothing */
	make(&k, &c);
	(void)gsa_start(&c);
	k.unreachable = true;
	CHECK(gsa_key_make(&c, key, sizeof(key), &n, POLLS) != NULL && n == 0, "a buffer that was never written is no key");

	/* late, and answers that are not */
	make(&k, &c);
	(void)gsa_start(&c);
	k.late = 20;
	CHECK(gsa_key_make(&c, key, sizeof(key), &n, POLLS) == NULL && k.waits >= 20, "a late answer waited for");
	harmless(&k, "after a late answer");
	k.late = 0;
	k.argc = 2;
	CHECK(gsa_key_make(&c, key, sizeof(key), &n, POLLS) != NULL, "an answer of two values");
	k.argc = 1;
	k.length = 5000;
	CHECK(gsa_key_make(&c, key, sizeof(key), &n, POLLS) != NULL && n == 0, "an answer longer than the buffer");
	k.length = ~0u;
	k.wrong_command = true;
	CHECK(IS(gsa_key_make(&c, key, sizeof(key), &n, POLLS), "an answer to something else"), "an answer to another command");
	harmless(&k, "after wrong answers");

	/* the mailbox fails: nothing more is sent until the next boot */
	for (int silent = 0; silent < 2; silent++) {
		make(&k, &c);
		(void)gsa_start(&c);
		k.no_ack = silent == 0;
		k.no_answer = silent == 1;
		CHECK(IS(gsa_slot_set(&c, wrapped, WRAPPED_LENGTH, POLLS), silent ? "the security processor took the message and did not answer" :
		    "the security processor did not take the message"), "silence has its sentence");
		CHECK(k.sent == 1 && k.waits == POLLS, "asked once, waited for its time");
		k.no_ack = k.no_answer = false;
		CHECK(gsa_key_make(&c, key, sizeof(key), &n, POLLS) != NULL && gsa_slot_clear(&c, POLLS) != NULL && k.sent == 1, "and never asked again");
		CHECK(empty(k.cache, GSA_BUFFER), "the buffer wiped all the same");
	}
}

static void
start_tests(void)
{
	static struct gsa k;
	struct gsa_client c;
	uint8_t key[256];
	uint32_t n;

	make(&k, &c);
	k.outstanding = 1;
	CHECK(gsa_start(&c) != NULL && k.open_writes == 0, "a message still waiting: not started, nothing written");
	CHECK(gsa_key_make(&c, key, sizeof(key), &n, POLLS) != NULL && k.sent == 0, "and nothing sent");
	make(&k, &c);
	k.status = MBA_STATUS_MSG | MBA_STATUS_ACK;
	k.msg[0] = 70 | 1u << 31;               /* somebody else's key, by its answer */
	k.msg[2] = 1;
	k.msg[3] = 32;
	k.late = 3;
	CHECK(gsa_start(&c) == NULL && c.dropped == 1 && k.status == 0, "an old answer thrown away");
	CHECK(gsa_key_make(&c, key, sizeof(key), &n, POLLS) == NULL && n == LONG_LENGTH, "the new one waited for");
	/* one that comes between two commands */
	k.msg[0] = 70 | 1u << 31;
	k.msg[2] = 1;
	k.msg[3] = 32;
	k.status = MBA_STATUS_MSG | MBA_STATUS_ACK;
	CHECK(gsa_key_make(&c, key, sizeof(key), &n, POLLS) == NULL && n == LONG_LENGTH && c.dropped == 2, "and between two commands");
	make(&k, &c);
	c.box.words = 8;
	CHECK(gsa_start(&c) != NULL && k.open_writes == 0, "a mailbox of another size");
	make(&k, &c);
	c.box.slots = 2;
	CHECK(gsa_start(&c) != NULL && k.open_writes == 0, "a mailbox of two messages");
}

/* the always-on core's firmware: another gate, two commands, one place */
static void
aoc_tests(void)
{
	static struct gsa k;
	struct gsa_client c;
	uint8_t key[256];
	uint32_t n;
	const struct gsa_aoc good = { 0x1c00000, 0x1000, 0x17a7ac0, 0x2000000 }, pq = { 0x1c00000, 0x5000, 0x17a7ac0, 0x2000000 };
	const uint32_t want[GSA_MSG_WORDS] = { 90, 4, 0x8ee00000u, 0, 0x8d200000u, 0 };
	const uint32_t want_pq[GSA_MSG_WORDS] = { 0x1a7d0010u, 6, 0x8ee00000u, 0, 0x8d200000u, 0, 0x17a7ac0, 0x5000 };

	make(&k, &c);
	CHECK(gsa_aoc_load(&c, &good, POLLS) != NULL && k.sent == 0, "nothing before the start");
	(void)gsa_start(&c);
	CHECK(gsa_aoc_load(&c, &good, POLLS) == NULL && k.loads == 1 && memcmp(k.load, want, sizeof(want)) == 0, "an image, word for word");
	CHECK(gsa_aoc_load(&c, &pq, POLLS) == NULL && k.loads == 2 && memcmp(k.load, want_pq, sizeof(want_pq)) == 0, "and one with the long header");
	k.error = 2;
	CHECK(IS(gsa_aoc_load(&c, &good, POLLS), "the security processor: authentication failed"), "an image it does not take");
	k.error = 77;
	CHECK(gsa_aoc_load(&c, &good, POLLS) != NULL, "an error without a name is one");
	k.error = 0;
	CHECK(gsa_key_make(&c, key, sizeof(key), &n, POLLS) == NULL && n == LONG_LENGTH, "keys after it as before");
	harmless(&k, "an image touches no key");
	k.wrong_command = true;
	CHECK(IS(gsa_aoc_load(&c, &good, POLLS), "an answer to something else"), "an answer to another command");
	k.wrong_command = false;

	/* what is never sent */
	k.loads = 0;
	const struct gsa_aoc bad[] = {
		{ 0x1c00000, 0x2000, 0x17a7ac0, 0x2000000 }, { 0x1c00000, 0, 0x17a7ac0, 0x2000000 },
		{ 0x1c00010, 0x1000, 0x17a7ac0, 0x2000000 }, { 0x1c00000, 0x1000, 0, 0x2000000 },
		{ 0x1c00000, 0x1000, 0x1c00001, 0x2000000 }, { 0x2000000, 0x1000, 0x17a7ac0, 0x2000000 },
		{ 0x2001000, 0x1000, 0x17a7ac0, 0x2000000 }, { 0x1ffc000, 0x5000, 0x17a7ac0, 0x2000000 },
		{ 0x3000000, 0x1000, 0x17a7ac0, 0x3001000 }, { 0xfffff000, 0x1000, 0x17a7ac0, 0x2000000 },
	};
	for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
		CHECK(gsa_aoc_load(&c, &bad[i], POLLS) != NULL, "an image that is not one");
	}
	CHECK(k.loads == 0, "is never sent");
	const struct gsa_aoc edge = { 0x1fff000, 0x1000, 0x1fff000, 0x2000000 };
	CHECK(gsa_aoc_load(&c, &edge, POLLS) == NULL && k.loads == 1, "one that just fits");
	/* the keys' gate does not know these commands */
	CHECK(gsa_command(&c, 90, key, 16, key, sizeof(key), &n, POLLS) != NULL &&
	    gsa_command(&c, 0x1a7d0010, key, 16, key, sizeof(key), &n, POLLS) != NULL && k.loads == 1, "and not by the keys' way");
	k.no_answer = true;
	CHECK(IS(gsa_aoc_load(&c, &good, POLLS), "the security processor took the message and did not answer"), "silence");
	k.no_answer = false;
	CHECK(gsa_aoc_load(&c, &good, POLLS) != NULL && k.loads == 2, "and never asked again");
}

int
main(void)
{
	msg_tests();
	call_tests();
	start_tests();
	aoc_tests();
	printf("lga_gsa_test: %d checks, %d failed\n", checks, failed);
	return failed != 0;
}
