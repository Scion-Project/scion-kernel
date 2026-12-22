// SPDX-License-Identifier: MIT-0
/*
 * The codec's firmware handed to the secure side and taken back (drivers/media/lga/hakios.lga_vpu_fw.h, _ta.h, _tree.h),
 * against a model of the 2 MB, of the service in Trusty and of the codec's power. The model counts what would kill a phone:
 * memory touched that is not ours, a request sent at the wrong moment, a power that comes back.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hakios.lga_vpu_fw.h"

static unsigned checks, failed;
#define OK(c) do { checks++; if (!(c)) { failed++; printf("lga-vpu-fw: line %d: %s\n", __LINE__, #c); } } while (0)

#define MEMORY          0x200000u
#define FILE_SIZE       70001u                  /* not a multiple of anything */

/* ---- the model ---- */

enum how { DONE, REFUSED, SILENT, SHORT, LONG, OTHER, NOT_SENT };       /* what comes of a request */

static struct {
	/* what the world is like */
	enum how how[3];                        /* by command */
	uint32_t result;                        /* of a refusal */
	bool no_channel, no_map, refuse_on, refuse_off, ones;
	uint32_t pc, start, busy;
	uint64_t kernel_page;                   /* a page the kernel gives out */
	/* what happened */
	bool on, open, mapped, secure, dirty;
	unsigned maps, unmaps, cleans, writes, sent[3], strange, bad, received, ons;
	uint8_t request[3][24];
	uint32_t pending, waited_ms;
	char order[64];
	uint8_t memory[MEMORY];
} m;

static void
mark(char c)
{
	size_t n = strlen(m.order);

	if (n + 1 < sizeof(m.order) && (n == 0 || m.order[n - 1] != c)) {
		m.order[n] = c;
	}
}

static uint32_t
block_rd(void *ctx, uint32_t off)
{
	(void)ctx;
	m.bad += !m.on;
	if (m.ones) {
		return ~0u;
	}
	return off == W6_VCPU_PC ? m.pc : off == W6_CORE_START ? m.start : off == W6_VPU_BUSY ? m.busy : 0;
}

static const char *
block_power(void *ctx, bool on)
{
	(void)ctx;
	mark(on ? '+' : '-');
	m.ons += on;
	if (on ? m.refuse_on : m.refuse_off) {
		return on ? "refused on" : "refused off";
	}
	m.on = on;
	return NULL;
}

static void
block_wait(void *ctx, uint32_t us)
{
	(void)ctx;
	(void)us;
}

static bool
kernels(void *ctx, uint64_t pa)
{
	OK(ctx == &m && pa >= 0xa1000000ULL && pa < 0xa1200000ULL && (pa & 4095) == 0);
	return pa == m.kernel_page;
}

static const char *
open_channel(void *ctx)
{
	(void)ctx;
	mark('o');
	if (m.no_channel) {
		return "no channel";
	}
	m.open = true;
	return NULL;
}

static const char *
map(void *ctx)
{
	(void)ctx;
	mark('m');
	m.maps++;
	if (m.no_map) {
		return "no map";
	}
	m.bad += m.mapped || m.secure;
	m.mapped = true;
	return NULL;
}

static void
wr32(void *ctx, uint32_t off, uint32_t v)
{
	(void)ctx;
	mark('w');
	m.writes++;
	m.bad += !m.mapped || m.secure || (off & 3) != 0 || off >= MEMORY;
	if ((off & 3) == 0 && off < MEMORY) {
		for (unsigned i = 0; i < 4; i++) {
			m.memory[off + i] = (uint8_t)(v >> (8 * i));
		}
	}
	m.dirty = true;
}

static void
clean(void *ctx)
{
	(void)ctx;
	mark('c');
	m.bad += !m.mapped || m.secure;
	m.cleans++;
	m.dirty = false;
}

static void
unmap(void *ctx)
{
	(void)ctx;
	mark('u');
	m.bad += !m.mapped;
	m.unmaps++;
	m.mapped = false;
}

static const char *
send(void *ctx, const uint8_t *req, uint32_t len)
{
	uint32_t command = len >= 4 ? lga_vpu_ta_get32(req) : 0;

	(void)ctx;
	if ((command != 1 && command != 2) || len != (command == 1 ? 24 : 8)) {
		m.strange++;
		return NULL;
	}
	mark(command == 1 ? 'P' : 'U');
	m.sent[command]++;
	memcpy(m.request[command], req, len);
	/* the service's own rules, and the bus's */
	m.bad += !m.open || m.mapped || m.dirty || m.on || (command == 1 ? m.secure : !m.secure);
	if (m.how[command] == NOT_SENT) {
		return "the channel is closed";
	}
	if (m.how[command] == DONE) {
		m.secure = command == 1;
	} else if (command == 1) {
		m.secure = true;                /* as bad as it can be: taken, and not said */
	}
	m.pending = command;
	return NULL;
}

static const char *
receive(void *ctx, uint8_t *rsp, uint32_t cap, uint32_t *len, uint32_t ms)
{
	enum how how = m.how[m.pending];
	uint32_t words[2] = { m.pending, how == REFUSED ? m.result : 0 };

	(void)ctx;
	OK(cap == 8);
	m.received++;
	m.waited_ms = ms;
	if (how == SILENT) {
		return "no answer in time";
	}
	if (how == OTHER) {
		words[0] ^= 3;
	}
	for (unsigned i = 0; i < 2; i++) {
		lga_vpu_ta_put32(rsp + 4 * i, words[i]);
	}
	*len = how == SHORT ? 4 : how == LONG ? 12 : 8;
	return NULL;
}

static const struct lga_vpu_hw block = { block_rd, block_power, block_wait, &m };
static const struct lga_vpu_fw_hw hw = { &block, kernels, open_channel, map, wr32, clean, unmap, send, receive, &m };

/* ---- a device tree, written ---- */

struct tree { uint8_t b[4096]; uint32_t at, names_at; char names[128]; };

static void
be32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v;
}

static void
word(struct tree *t, uint32_t v)
{
	be32(t->b + t->at, v);
	t->at += 4;
}

static void
bytes(struct tree *t, const void *p, uint32_t n)
{
	memcpy(t->b + t->at, p, n);
	t->at = (t->at + n + 3) & ~3u;
}

static void
node(struct tree *t, const char *name)
{
	word(t, 1);
	bytes(t, name, (uint32_t)strlen(name) + 1);
}

static void
property(struct tree *t, const char *name, const void *value, uint32_t len)
{
	word(t, 3);
	word(t, len);
	word(t, t->names_at);
	strcpy(t->names + t->names_at, name);
	t->names_at += (uint32_t)strlen(name) + 1;
	bytes(t, value, len);
}

static void
range(struct tree *t, uint64_t base, uint64_t size, unsigned words)
{
	uint8_t v[24] = { 0 };

	be32(v, (uint32_t)(base >> 32)); be32(v + 4, (uint32_t)base);
	be32(v + 8, (uint32_t)(size >> 32)); be32(v + 12, (uint32_t)size);
	property(t, "reg", v, words * 4);
}

static void
cells(struct tree *t, uint32_t address, uint32_t size)
{
	uint8_t v[4];

	be32(v, address);
	property(t, "#address-cells", v, 4);
	be32(v, size);
	property(t, "#size-cells", v, 4);
}

struct wish {                                   /* what is wrong with it; all zero: nothing */
	uint64_t base, size, other, other_size;
	uint32_t address_cells, size_cells;
	const char *name, *status, *parent;
	unsigned words, copies, elsewhere, end_more;
};

static size_t
tree(struct tree *t, struct wish w)
{
	memset(t, 0, sizeof(*t));
	t->at = 56;
	node(t, "");
	cells(t, 1, 1);                         /* the root's own are not the reservations' */
	node(t, "chosen");
	property(t, "status", "disabled", 9);
	if (w.elsewhere) {
		node(t, "vpu_fw@a1000000");
		range(t, 0xa1000000, 0x200000, 4);
		word(t, 2);
	}
	word(t, 2);
	node(t, w.parent ? w.parent : "reserved-memory");
	cells(t, w.address_cells ? w.address_cells : 2, w.size_cells ? w.size_cells : 2);
	node(t, "faceauth@a0f00000");
	property(t, "status", "disabled", 9);
	range(t, w.other_size ? w.other : 0xa0f00000, w.other_size ? w.other_size : 0x100000, 4);
	word(t, 2);
	for (unsigned i = 0; i < (w.copies ? w.copies : 1); i++) {
		node(t, w.name ? w.name : "vpu_fw@a1000000");
		range(t, w.base ? w.base : 0xa1000000, w.size ? w.size : 0x200000, w.words ? w.words : 4);
		if (w.status) {
			property(t, "status", w.status, (uint32_t)strlen(w.status) + 1);
		}
		word(t, 4);
		word(t, 2);
	}
	node(t, "iif_wait_table@a1360000");
	range(t, 0xa1360000, 0x20000, 4);
	word(t, 2);
	word(t, 2);
	node(t, "ufs@3c400000");                /* after the reservations: a reg of its own */
	range(t, 0xa1000000, 0x1000, 4);
	word(t, 2);
	word(t, 2);
	if (w.end_more) {
		word(t, 2);
	}
	word(t, 9);
	be32(t->b, 0xd00dfeed);
	be32(t->b + 8, 56);
	be32(t->b + 12, t->at);
	be32(t->b + 32, t->names_at);
	be32(t->b + 36, t->at - 56);
	memcpy(t->b + t->at, t->names, t->names_at);
	be32(t->b + 4, t->at + t->names_at);
	return t->at + t->names_at;
}

static bool
says(const char *text, const char *part)
{
	return text != NULL && strstr(text, part) != NULL;
}

/* the same tree in memory that ends where it ends, so that the sanitizers see a read past it */
static const char *
tree_of(struct wish w)
{
	static struct tree t;
	size_t n = tree(&t, w);
	uint8_t *exact = malloc(n);
	const char *why;

	memcpy(exact, t.b, n);
	why = lga_vpu_tree_wrong(exact, n);
	free(exact);
	return why;
}

static void
trees(void)
{
	static struct tree t;
	size_t n;
	uint8_t *exact;
	uint32_t seed = 1;

	OK(tree_of((struct wish){ 0 }) == NULL);
	OK(tree_of((struct wish){ .status = "okay" }) == NULL && tree_of((struct wish){ .status = "ok" }) == NULL);
	OK(says(tree_of((struct wish){ .status = "disabled" }), "switched off"));
	OK(says(tree_of((struct wish){ .base = 0xa1200000 }), "not where"));
	OK(says(tree_of((struct wish){ .base = 0x1a1000000 }), "not where"));
	OK(says(tree_of((struct wish){ .size = 0x100000 }), "not where") && says(tree_of((struct wish){ .size = 0x400000 }), "not where"));
	OK(says(tree_of((struct wish){ .words = 2 }), "not where") && says(tree_of((struct wish){ .words = 6 }), "not where"));
	OK(says(tree_of((struct wish){ .address_cells = 1 }), "another way") && says(tree_of((struct wish){ .size_cells = 1 }), "another way"));
	OK(says(tree_of((struct wish){ .name = "vpu_fw@a2000000" }), "overlaps"));
	OK(says(tree_of((struct wish){ .name = "vpu_fw@a2000000", .base = 0xa2000000 }), "keeps no memory"));
	OK(says(tree_of((struct wish){ .parent = "reserved" }), "keeps no memory"));
	OK(says(tree_of((struct wish){ .parent = "reserved", .elsewhere = 1 }), "keeps no memory"));
	OK(tree_of((struct wish){ .elsewhere = 1 }) == NULL);
	OK(says(tree_of((struct wish){ .copies = 2 }), "keeps no memory"));
	/* its neighbours */
	OK(says(tree_of((struct wish){ .other = 0xa0f00000, .other_size = 0x100001 }), "overlaps"));
	OK(says(tree_of((struct wish){ .other = 0xa1100000, .other_size = 1 }), "overlaps"));
	OK(says(tree_of((struct wish){ .other = 0xa11fffff, .other_size = 1 }), "overlaps"));
	OK(says(tree_of((struct wish){ .other = 0x80000000, .other_size = 0x80000000 }), "overlaps"));
	OK(tree_of((struct wish){ .other = 0xa1200000, .other_size = 0x1000 }) == NULL);

	/* no tree, and every tree cut short */
	n = tree(&t, (struct wish){ 0 });
	OK(says(lga_vpu_tree_wrong(NULL, 0), "no device tree") && says(lga_vpu_tree_wrong(t.b, 39), "no device tree"));
	OK(lga_vpu_tree_length(t.b) == n);
	OK(says(lga_vpu_tree_wrong(t.b, n - 1), "no device tree"));
	t.b[0] ^= 1;
	OK(says(lga_vpu_tree_wrong(t.b, n), "no device tree") && lga_vpu_tree_length(t.b) == 0);
	t.b[0] ^= 1;
	be32(t.b + 4, 39);
	OK(lga_vpu_tree_length(t.b) == 0);
	be32(t.b + 4, 4u << 20);
	OK(lga_vpu_tree_length(t.b) == 4u << 20);
	be32(t.b + 4, (4u << 20) + 1);
	OK(lga_vpu_tree_length(t.b) == 0);
	for (uint32_t cut = 0; cut + 56 < n; cut += 4) {
		n = tree(&t, (struct wish){ 0 });
		be32(t.b + 36, cut);
		OK(cut >= t.at - 56 || lga_vpu_tree_wrong(t.b, n) != NULL);
	}
	/* the same with the names in front: what is read past the end of the nodes is past the end of the memory */
	for (uint32_t cut = 0, full = 1; cut <= full; cut++) {
		uint32_t names = (t.names_at + 3) & ~3u;

		full = t.at - 56;
		exact = malloc(40 + names + cut);
		memcpy(exact, t.b, 40);
		memcpy(exact + 40, t.names, names);
		memcpy(exact + 40 + names, t.b + 56, cut);
		be32(exact + 4, 40 + names + cut);
		be32(exact + 8, 40 + names);
		be32(exact + 12, 40);
		be32(exact + 36, cut);
		OK((lga_vpu_tree_wrong(exact, 40 + names + cut) == NULL) == (cut == full));
		free(exact);
	}
	OK(says(tree_of((struct wish){ .end_more = 1 }), "damaged"));
	n = tree(&t, (struct wish){ 0 });
	be32(t.b + 32, 8);                      /* names that are not there */
	OK(says(lga_vpu_tree_wrong(t.b, n), "damaged"));
	/* any byte wrong, or many: it says something and reads nothing outside */
	exact = malloc(n);
	for (unsigned round = 0; round < 20000; round++) {
		tree(&t, (struct wish){ 0 });
		memcpy(exact, t.b, n);
		for (unsigned hits = 1 + round % 4; hits > 0; hits--) {
			seed = seed * 1103515245u + 12345u;
			exact[(seed >> 8) % n] = round & 1 ? 0xff : (uint8_t)(seed >> 3);
		}
		(void)lga_vpu_tree_wrong(exact, n);
	}
	free(exact);

	/* where a tree may be read from */
	OK(lga_vpu_tree_apart(0x90000000, 700000) && lga_vpu_tree_apart(0x880000000ULL, 700000));
	OK(!lga_vpu_tree_apart(0x7ffff000, 40) && !lga_vpu_tree_apart(1ULL << 36, 40));
	OK(lga_vpu_tree_apart(0xa0fff000, 4096) && !lga_vpu_tree_apart(0xa0fff000, 4097));
	OK(lga_vpu_tree_apart(0xa1200000, 1) && !lga_vpu_tree_apart(0xa11fffff, 1) && !lga_vpu_tree_apart(0x90000000, 0x40000000));
}

/* ---- the bytes ---- */

static void
messages(void)
{
	static const uint8_t want1[24] = { 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xa1, 0, 0, 0, 0, 0, 0, 0x20, 0, 0x44, 0x33, 2, 0 };
	static const uint8_t want2[8] = { 2 };
	uint8_t req[24], rsp[8] = { 1, 0, 0, 0, 7, 0, 0, 0x80 };
	uint32_t result = 5;

	OK(strcmp(LGA_VPU_TA_PORT, "com.android.trusty.pixel.codec3p") == 0 && LGA_VPU_TA_ANSWER_MS == 10000);
	OK(lga_vpu_ta_protect(req, 0x23344) == 24 && memcmp(req, want1, 24) == 0 && lga_vpu_ta_wrong(req, 24) == NULL);
	/* the list: every other length, and every one of the bytes changed, stays here */
	for (uint32_t len = 0; len <= 24; len++) {
		OK((lga_vpu_ta_wrong(req, len) == NULL) == (len == 24));
	}
	lga_vpu_ta_unprotect(req);
	for (uint32_t len = 0; len <= 24; len++) {
		OK((lga_vpu_ta_wrong(req, len) == NULL) == (len == 8));
	}
	for (unsigned at = 0; at < 24; at++) {
		for (unsigned bit = 0; bit < 8; bit++) {
			uint32_t size;

			lga_vpu_ta_protect(req, 0x23344);
			req[at] ^= 1u << bit;
			size = lga_vpu_ta_get32(req + 20);
			OK((lga_vpu_ta_wrong(req, 24) == NULL) == (at >= 20 && size != 0 && size <= 0x100000));
		}
	}
	lga_vpu_ta_protect(req, 0);
	OK(lga_vpu_ta_wrong(req, 24) != NULL);
	lga_vpu_ta_protect(req, 0x100000);
	OK(lga_vpu_ta_wrong(req, 24) == NULL);
	lga_vpu_ta_protect(req, 0x100001);
	OK(lga_vpu_ta_wrong(req, 24) != NULL);
	OK(lga_vpu_ta_unprotect(req) == 8 && memcmp(req, want2, 8) == 0 && lga_vpu_ta_wrong(req, 8) == NULL);
	for (unsigned at = 0; at < 64; at++) {
		lga_vpu_ta_unprotect(req);
		req[at / 8] ^= 1u << (at % 8);
		OK(lga_vpu_ta_wrong(req, 8) != NULL);
	}
	for (uint32_t command = 0; command < 300; command++) {
		lga_vpu_ta_protect(req, 0x23344);
		lga_vpu_ta_put32(req, command);
		OK((lga_vpu_ta_wrong(req, 24) == NULL) == (command == 1) && (lga_vpu_ta_wrong(req, 8) == NULL) == (command == 2));
	}

	OK(lga_vpu_ta_answer(1, rsp, 8, &result) == NULL && result == 0x80000007u);
	result = 5;
	OK(says(lga_vpu_ta_answer(2, rsp, 8, &result), "another command") && result == 5);
	OK(says(lga_vpu_ta_answer(1, rsp, 7, &result), "another length") && says(lga_vpu_ta_answer(1, rsp, 9, &result), "another length"));
	OK(result == 5);
}

/* ---- the whole way ---- */

static uint8_t file[LGA_VPU_FW_MAX + 1];
static struct tree good_tree;
static size_t good_size;
static struct lga_vpu_fw fw;

static void
fresh(void)
{
	memset(&m, 0, sizeof(m));
	memset(m.memory, 0xee, sizeof(m.memory));
	memset(&fw, 0, sizeof(fw));
}

static const char *
go(void)
{
	return lga_vpu_fw_hand_over(&fw, &hw, file, FILE_SIZE, good_tree.b, good_size);
}

/* nothing was touched, nothing sent, and nothing is switched on */
static bool
untouched(void)
{
	return m.maps == 0 && m.writes == 0 && m.sent[1] == 0 && m.sent[2] == 0 && m.strange == 0 && m.bad == 0 && fw.mem == LGA_VPU_MEM_OURS &&
	    !fw.accepted;
}

static void
good(void)
{
	bool rest = true;

	fresh();
	OK(go() == NULL);
	OK(strcmp(m.order, "+-omcwcuPU") == 0);
	OK(m.bad == 0 && m.strange == 0 && m.sent[1] == 1 && m.sent[2] == 1 && m.received == 2 && m.waited_ms == 10000);
	OK(!m.on && m.ons == 1 && !m.mapped && !m.secure && m.maps == 1 && m.unmaps == 1);
	OK(fw.accepted && fw.off && fw.mem == LGA_VPU_MEM_OURS && fw.answers == 2 && fw.answer_len == 8 && fw.answer[0] == 2 && fw.answer[1] == 0);
	OK(memcmp(m.memory, file, FILE_SIZE) == 0);
	for (uint32_t i = FILE_SIZE; i < MEMORY; i++) {
		rest = rest && m.memory[i] == 0;
	}
	OK(rest && m.writes == MEMORY / 4);
	OK(lga_vpu_ta_get32(m.request[1] + 20) == FILE_SIZE && lga_vpu_ta_get32(m.request[1] + 8) == 0xa1000000);
	/* and again, as after a sleep: the memory came back */
	OK(go() == NULL && m.bad == 0 && m.sent[1] == 2 && m.sent[2] == 2 && !m.secure);
}

static void
before(void)
{
	struct tree other;
	size_t n;

	/* the file */
	fresh();
	OK(says(lga_vpu_fw_hand_over(&fw, &hw, file, 100, good_tree.b, good_size), "too short") && untouched() && m.ons == 0);
	fresh();
	OK(says(lga_vpu_fw_hand_over(&fw, &hw, file, LGA_VPU_FW_MAX + 1, good_tree.b, good_size), "longer") && untouched() && m.ons == 0);
	/* the tree */
	fresh();
	n = tree(&other, (struct wish){ .size = 0x100000 });
	OK(says(lga_vpu_fw_hand_over(&fw, &hw, file, FILE_SIZE, other.b, n), "not where") && untouched() && m.ons == 0);
	fresh();
	OK(says(lga_vpu_fw_hand_over(&fw, &hw, file, FILE_SIZE, NULL, 0), "no device tree") && untouched() && m.ons == 0);
	/* the kernel's own memory: the first page, the last, one between */
	for (unsigned i = 0; i < 3; i++) {
		fresh();
		m.kernel_page = (uint64_t[]){ 0xa1000000, 0xa11ff000, 0xa1101000 }[i];
		OK(says(go(), "in use by this kernel") && untouched() && m.ons == 0);
	}
	/* the codec */
	fresh();
	m.refuse_on = true;
	OK(says(go(), "refused on") && untouched() && !m.open);
	fresh();
	m.refuse_off = true;
	OK(says(go(), "refused off") && untouched() && !m.open && fw.look.left_on);
	fresh();
	m.busy = 1;
	OK(says(go(), "does not become idle") && untouched() && !m.open && fw.look.left_on);
	fresh();
	m.pc = 0x100;
	OK(says(go(), "something before this kernel") && untouched() && !m.open && !m.on);
	fresh();
	m.start = 1;
	OK(says(go(), "something before this kernel") && untouched() && !m.open && !m.on);
	fresh();
	m.ones = true;
	OK(go() != NULL && untouched() && !m.open);
	/* the service, the mapping */
	fresh();
	m.no_channel = true;
	OK(says(go(), "no channel") && untouched() && !m.on);
	fresh();
	m.no_map = true;
	OK(says(go(), "no map") && m.writes == 0 && m.sent[1] == 0 && fw.mem == LGA_VPU_MEM_OURS && !m.on);
}

/* the memory is gone: the same call again, and each of its parts, do nothing at all */
static void
gone(void)
{
	unsigned sent = m.sent[1] + m.sent[2], maps = m.maps, writes = m.writes, ons = m.ons, received = m.received;

	OK(fw.mem == LGA_VPU_MEM_GONE && !m.on && !m.mapped && m.bad == 0 && m.strange == 0);
	OK(says(go(), "not ours any more"));
	fw.off = true;
	OK(says(lga_vpu_fw_place(&fw, &hw, file, FILE_SIZE), "not touched"));
	OK(says(lga_vpu_fw_ask(&fw, &hw, 1, FILE_SIZE), "nothing sent") && says(lga_vpu_fw_ask(&fw, &hw, 2, 0), "nothing sent"));
	OK(sent == m.sent[1] + m.sent[2] && maps == m.maps && writes == m.writes && ons == m.ons && received == m.received && m.strange == 0);
	OK(fw.mem == LGA_VPU_MEM_GONE);
}

static void
refused(void)
{
	static const uint32_t results[] = { 1, 0xffffffffu, 0x80000000u, 0x100 };

	for (unsigned command = 1; command <= 2; command++) {
		for (enum how how = REFUSED; how <= NOT_SENT; how++) {
			for (unsigned i = 0; i < (how == REFUSED ? 4 : 1); i++) {
				fresh();
				m.how[command] = how;
				m.result = results[i];
				OK(go() != NULL);
				OK(m.sent[1] == 1 && m.sent[2] == command - 1 && fw.accepted == (command == 2));
				gone();
			}
		}
	}
	fresh();
	m.how[1] = REFUSED;
	m.result = 13;
	OK(says(go(), "refuses the firmware") && fw.answers == 1 && fw.answer[0] == 1 && fw.answer[1] == 13);
	fresh();
	m.how[2] = REFUSED;
	m.result = 14;
	OK(says(go(), "keeps the memory") && fw.answers == 2 && fw.answer[0] == 2 && fw.answer[1] == 14);
	fresh();
	m.how[1] = SHORT;
	OK(says(go(), "another length") && fw.answer_len == 4);
	fresh();
	m.how[1] = SILENT;
	OK(says(go(), "no answer") && fw.answers == 0);
}

/* the parts, out of their order */
static void
order(void)
{
	fresh();
	m.open = true;
	fw.off = true;
	OK(says(lga_vpu_fw_ask(&fw, &hw, 2, 0), "nothing sent"));               /* nothing was given: nothing to take back */
	OK(says(lga_vpu_fw_ask(&fw, &hw, 0, 0), "nothing sent") && says(lga_vpu_fw_ask(&fw, &hw, 3, FILE_SIZE), "nothing sent"));
	OK(untouched() && m.received == 0);
	fw.off = false;                                                         /* a codec that may be running */
	OK(says(lga_vpu_fw_ask(&fw, &hw, 1, FILE_SIZE), "may be running") && untouched());
	fw.off = true;
	OK(lga_vpu_fw_ask(&fw, &hw, 1, FILE_SIZE) == NULL && fw.mem == LGA_VPU_MEM_GIVEN && m.secure);
	OK(says(lga_vpu_fw_ask(&fw, &hw, 1, FILE_SIZE), "nothing sent"));       /* twice */
	OK(says(lga_vpu_fw_place(&fw, &hw, file, FILE_SIZE), "not touched") && says(go(), "not ours any more") && m.maps == 0);
	OK(!fw.off);                                                            /* go() has to see it off for itself */
	OK(says(lga_vpu_fw_ask(&fw, &hw, 2, 0), "may be running") && fw.mem == LGA_VPU_MEM_GIVEN && m.sent[2] == 0);
	fw.off = true;
	OK(lga_vpu_fw_ask(&fw, &hw, 2, 0) == NULL && fw.mem == LGA_VPU_MEM_OURS && !m.secure && m.bad == 0);
	/* a request the list turns away is not sent, and that is the end of it */
	OK(says(lga_vpu_fw_ask(&fw, &hw, 1, 0), "file size") && m.sent[1] == 1 && fw.mem == LGA_VPU_MEM_GONE);
}

int
main(void)
{
	for (uint32_t i = 0; i < sizeof(file); i++) {
		file[i] = (uint8_t)(i * 7 + (i >> 8) + 1);
	}
	good_size = tree(&good_tree, (struct wish){ 0 });
	messages();
	trees();
	good();
	before();
	refused();
	order();
	printf("lga-vpu-fw: %u checks, %u failed\n", checks, failed);
	return failed != 0;
}
