// SPDX-License-Identifier: MIT-0
/*
 * The modem's files (hakios.modem_store.h) and the service it asks for them (hakios.s5400_rfs.h), the modem's side played here
 * as the header's head describes it. The phone's own two files lie in memory nothing may write: a write that reached them
 * would end this program. Part of tools/modem/s5400-codec-test.sh.
 */
#include <sys/mman.h>
#include "check.h"
#include "hakios.s5400_rfs.h"

#define NV              5000u
#define PROTECTED       4096u
#define NV_MOST         8192u
#define OTHERS          2u              /* files of its own the modem gets memory for here */

static struct s5400_rfs r;
static uint8_t *base;                   /* read-only pages: the two files */
static uint8_t out[S5400_RFS_MESSAGE];

static void
start(void)
{
	base = mmap(NULL, 16384, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	for (uint32_t i = 0; i < 16384; i++) {
		base[i] = (uint8_t)(i * 7 + 1);
	}
	mprotect(base, 16384, PROT_READ);
	CHECK(modem_store_open(&r.file[0].store, base, NV, malloc(NV_MOST), NV_MOST, false), "the first file opened");
	CHECK(modem_store_open(&r.file[1].store, base + 8192, PROTECTED, malloc(PROTECTED), PROTECTED, true), "the second");
	r.file[0].coming = malloc(NV_MOST);
	r.file[1].coming = malloc(PROTECTED);
	for (uint32_t i = 2; i < 2 + OTHERS; i++) {
		CHECK(modem_store_open(&r.file[i].store, NULL, 0, malloc(S5400_RFS_OTHER), S5400_RFS_OTHER, false), "one of its own");
		r.file[i].coming = malloc(S5400_RFS_OTHER);
	}
	s5400_rfs_restart(&r);
}

/* a message of words, then n bytes; what comes back */
static uint32_t
ask(uint32_t command, uint32_t transaction, const uint32_t *words, uint32_t count, const void *more, uint32_t n)
{
	uint32_t length = 8 + 4 * count + n, got;
	uint8_t *m = malloc(length);            /* exactly that: a byte read past it is seen */

	put32(m, command | transaction << 16);
	put32(m + 4, 4 * count + n);
	for (uint32_t i = 0; i < count; i++) {
		put32(m + 8 + 4 * i, words[i]);
	}
	if (n != 0) {
		memcpy(m + 8 + 4 * count, more, n);
	}
	got = s5400_rfs_message(&r, m, length, out);
	free(m);
	return got;
}
#define ASK(command, transaction, ...) ask(command, transaction, (const uint32_t[]){ __VA_ARGS__ }, sizeof((const uint32_t[]){ __VA_ARGS__ }) / 4, NULL, 0)

static bool
status(uint32_t n, uint32_t transaction, uint32_t code, uint32_t id)
{
	return n >= 16 && le32(out) == (3 | transaction << 16) && le32(out + 4) == 8 && le32(out + 8) == code && le32(out + 12) == id;
}

/* the modem reads a file whole; true: it is `want` */
static bool
reads(uint32_t id, uint32_t at, const uint8_t *want, uint32_t size)
{
	uint32_t done = 0, n = ASK(RFS_DO, 9, id, at, size, 1);

	at = at == S5400_RFS_GO_ON && n >= 16 ? le32(out + 12) : at;
	while (n > 20 && le32(out) == (1 | 9 << 16)) {
		uint32_t piece = le32(out + 16);

		if (le32(out + 8) != id || le32(out + 12) != at + done || piece == 0 || piece > 2012 || n != 20 + piece || le32(out + 4) != 12 + piece ||
		    piece > size - done || memcmp(out + 20, want + done, piece) != 0) {
			return false;
		}
		done += piece;
		n = ASK(1, 9, 0, id);
	}
	return done == size && status(n, 9, 0, id);
}

static bool
writes(uint32_t id, uint32_t at, const uint8_t *data, uint32_t size)
{
	uint32_t done = 0, n = ASK(RFS_DO, 5, id, at, size, 2);

	while (n == 20 && le32(out) == (2 | 5 << 16)) {
		uint32_t piece = le32(out + 16);

		if (le32(out + 8) != id || le32(out + 12) != at + done || piece == 0 || piece > size - done) {
			return false;
		}
		n = ask(2, 5, (uint32_t[]){ 0, id, piece }, 3, data + done, piece);
		done += piece;
	}
	return done == size && status(n, 5, 0, id);
}

static void
phone_files(void)
{
	uint8_t data[6000];

	for (uint32_t i = 0; i < sizeof(data); i++) {
		data[i] = (uint8_t)rnd();
	}
	CHECK(reads(1, 0, base, NV) && reads(3, 0, base + 8192, PROTECTED), "the phone's two files, whole and as they are");
	CHECK(reads(1, 100, base + 100, 2012) && reads(1, 4999, base + 4999, 1), "parts of one");
	CHECK(reads(1, 0, base, 10) && reads(1, S5400_RFS_GO_ON, base + 10, 20), "on from where the last ended");
	CHECK(status(ASK(RFS_DO, 1, 1, 1, NV, 1), 1, RFS_WRONG, 1), "past its end: refused");
	CHECK(status(ASK(RFS_DO, 1, 1, 0xfffffff0, 0x20, 1), 1, RFS_WRONG, 1), "an offset and a count that run over");
	CHECK(writes(1, 200, data, 4500) && reads(1, 200, data, 4500) && reads(1, 0, base, 200) && reads(1, 4700, base + 4700, 300),
	    "a write is read back, and nothing beside it has changed");
	CHECK(writes(1, 5000, data, 100) && r.file[0].store.size == 5100 && reads(1, 5000, data, 100), "a write behind its end makes it longer");
	CHECK(status(ASK(RFS_DO, 1, 1, NV_MOST - 1, 2, 2), 1, RFS_WRONG, 1), "a write past its place");
	CHECK(base[200] == (uint8_t)(200 * 7 + 1), "the phone's own is as it was");
	/* the protected one: only after it is asked for, and once */
	CHECK(status(ASK(RFS_DO, 1, 3, 0, 10, 2), 1, RFS_CANNOT_WRITE, 3), "the protected file is not written unasked");
	CHECK(status(ASK(RFS_UNPROTECT, 2, 3), 2, 0, 3) && writes(3, 0, data, 10) && reads(3, 0, data, 10), "asked: once");
	CHECK(status(ASK(RFS_DO, 1, 3, 0, 10, 2), 1, RFS_CANNOT_WRITE, 3), "not twice");
	CHECK(status(ASK(RFS_UNPROTECT, 2, 3), 2, 0, 3) && status(ASK(RFS_PROTECT, 2, 3), 2, 0, 3) &&
	    status(ASK(RFS_DO, 1, 3, 0, 10, 2), 1, RFS_CANNOT_WRITE, 3), "nor when it is protected again");
	CHECK(status(ASK(RFS_UNPROTECT, 2, 1), 2, RFS_WRONG, 1), "that is the protected file's alone");
	/* the copy it wants on the disk */
	CHECK(ASK(RFS_BACKUP, 3, 3) == 0 && status(ASK(RFS_BACKUP_SAY, 4, 3), 4, RFS_NO_BACKUP, 3), "no copy on the disk, and it is told so");
	/* it starts anew in the same boot: what it wrote is still there */
	s5400_rfs_restart(&r);
	CHECK(reads(1, 200, data, 4500) && status(ASK(RFS_DO, 1, 3, 0, 1, 2), 1, RFS_CANNOT_WRITE, 3), "a new start: its writes stay, the lock is back");
}

static uint32_t
open_as(uint32_t id, const char *name, uint32_t length)
{
	return ask(RFS_OPEN, 7, (uint32_t[]){ id, length }, 2, name, length);
}

static void
own_files(void)
{
	uint8_t data[3000];
	uint32_t n;

	memset(data, 0x5a, sizeof(data));
	n = open_as(1, "nv_normal.bin", 14);
	CHECK(n == 20 && status(n, 7, 0, 1) && le32(out + 16) == r.file[0].store.size, "the NV file opened by its name, its size said");
	CHECK(status(ASK(RFS_DO, 8, 1, 0, 1, 1), 8, RFS_WRONG, 1) && ASK(3, 7, 0, 1) == 0 && ASK(RFS_DO, 8, 1, 0, 1, 1) != 16, "used when the modem has said yes");
	CHECK(ASK(1, 8, 0, 1) == 16, "(that one ended)");
	CHECK(status(open_as(1, "nv_protected.bin", 16), 7, RFS_CANNOT_OPEN, 1), "one file under the other's number");
	n = open_as(4, "log/a", 5);
	CHECK(n == 20 && status(n, 7, 0, 4) && le32(out + 16) == 0 && ASK(3, 7, 0, 4) == 0, "one of its own: new and empty");
	CHECK(status(ASK(RFS_DO, 8, 4, 0, 10, 1), 8, RFS_END, 4), "nothing in it");
	CHECK(writes(4, 0, data, 3000) && reads(4, 0, data, 3000), "it is written and read");
	CHECK(status(ASK(RFS_DO, 8, 4, 3000, 1, 1), 8, RFS_END, 4), "its end");
	CHECK(status(ASK(RFS_DO, 8, 4, 0, S5400_RFS_OTHER + 1, 2), 8, RFS_WRONG, 4), "it has a largest size");
	CHECK(status(open_as(5, "log/a", 5), 7, RFS_CANNOT_OPEN, 5), "not twice at once");
	CHECK(status(open_as(4, "log/b", 5), 7, RFS_CANNOT_OPEN, 4), "nor another under its number");
	CHECK(status(ASK(RFS_CLOSE, 6, 4), 6, 0, 4) && ASK(3, 6, 0, 4) == 0 && status(ASK(RFS_DO, 8, 4, 0, 1, 1), 8, RFS_WRONG, 4), "closed");
	n = open_as(9, "log/a", 5);
	CHECK(n == 20 && le32(out + 16) == 3000 && ASK(3, 7, 0, 9) == 0 && reads(9, 0, data, 3000), "opened again under another number: what it wrote");
	CHECK(status(open_as(10, "/etc/passwd", 11), 7, RFS_CANNOT_OPEN, 10), "no path of its own");
	CHECK(status(open_as(10, "a\0b", 3), 7, RFS_CANNOT_OPEN, 10) && status(open_as(3000, "b", 1), 7, RFS_CANNOT_OPEN, 3000) &&
	    status(open_as(10, "\0\0", 2), 7, RFS_CANNOT_OPEN, 10), "no such name, no such number");
	n = open_as(10, "b", 1);
	CHECK(n == 20 && ASK(3, 7, 1, 10) == 0 && status(ASK(RFS_DO, 8, 10, 0, 1, 1), 8, RFS_WRONG, 10), "the modem gave it up itself");
	CHECK(status(open_as(11, "c", 1), 7, RFS_CANNOT_OPEN, 11), "no more memory for others: it cannot open it, and goes on without");
	/* an exchange broken off */
	CHECK(ASK(RFS_DO, 8, 1, 0, 3000, 2) == 20 && ask(2, 8, (uint32_t[]){ 0, 1, 7 }, 3, data, 7) == 16 && le32(out + 8) == RFS_CANNOT_WRITE,
	    "a piece of another length: over");
	CHECK(ASK(RFS_DO, 8, 1, 0, 3000, 2) == 20 && ask(2, 8, (uint32_t[]){ 0, 1, 2012 }, 3, data, 100) == 16 && le32(out + 8) == RFS_CANNOT_WRITE,
	    "a piece the message does not have");
	CHECK(ASK(RFS_DO, 8, 1, 0, 3000, 2) == 20 && ask(2, 8, (uint32_t[]){ 0, 1, 2012 }, 3, data, 2012) == 20 && ASK(2, 8, 4, 1) == 0,
	    "the modem gives up in the middle");
	CHECK(!reads(1, 0, data, 100), "and nothing of it was written");
}

static void
hostile(void)
{
	for (uint32_t i = 0; i < 400000; i++) {
		static const uint32_t commands[] = { 1, 2, 3, 4, 5, 6, 7, 8, 0x101, 0x102, 9, 0 };
		uint32_t n = rnd() % 64, got;
		uint8_t *m;

		if (rnd() % 16 == 0) {
			n = rnd() % 2200;
		}
		m = malloc(n + 1);
		for (uint32_t k = 0; k < n; k++) {
			m[k] = (uint8_t)rnd();
		}
		if (n >= 28) {
			put32(m, commands[rnd() % 12]);
			put32(m + 4, rnd() % 4 == 0 ? rnd() : n - 8);
			put32(m + 8, rnd() % 6);
			put32(m + 12, rnd() % 3 == 0 ? rnd() % 9000 : rnd() % 12);
			put32(m + 16, rnd() % 3 == 0 ? rnd() : rnd() % 3000);
			put32(m + 20, rnd() % 4);
		}
		got = s5400_rfs_message(&r, m, n, out);
		if (got > sizeof(out)) {
			CHECK(false, "an answer longer than its place");
			free(m);
			return;
		}
		free(m);
	}
	CHECK(base[0] == 1 && r.file[0].store.size <= NV_MOST, "all of it answered or not, and the phone's files as they were");
}

int
main(void)
{
	struct modem_store s;
	uint8_t few[4] = { 0 };

	CHECK(!modem_store_open(&s, few, 5, few, 4, false) && !modem_store_open(&s, NULL, 1, few, 4, false), "a file that does not fit its memory");
	CHECK(modem_store_open(&s, NULL, 0, few, 4, true) && !modem_store_write(&s, 0, (const uint8_t *)"x", 1) && s.size == 0, "a locked one is not written");
	start();
	phone_files();
	own_files();
	hostile();
	return report("files");
}
