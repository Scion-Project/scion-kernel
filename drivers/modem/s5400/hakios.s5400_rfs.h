/* SPDX-License-Identifier: MIT-0 */
/*
 * hakios.s5400_rfs.h: the modem's file service: it asks for its files on a channel of its own, reads them in pieces and writes
 * them in pieces. This is the conversation, a message in and at most one out; the files are hakios.modem_store.h's, so a write
 * changes memory and nothing else. Plain C over bytes: no kernel; the caller has the state. Host test:
 * tools/modem/s5400-codec-test.sh.
 *
 *   u16 command, u16 transaction, u32 length of the body; body. An answer has the request's transaction.
 *
 *   the modem reads:  6 (id, offset, count, 1) > 1 (id, offset, count, bytes) < 1 (status, id) ... < 3 (status, id)
 *   the modem writes: 6 (id, offset, count, 2) > 2 (id, offset, count) < 2 (status, id, count, bytes) ... < 3 (status, id)
 *   it opens a file:  4 (id, length, name) < 3 (status, id, size) > 3 (status, id): open from here on
 *   it closes one:    5 (id) < 3 (status, id) > 3 (status, id)
 *   7 and 8 (id): its protected NV file may be written once, or no longer
 *   0x101 and 0x102 (id): a second copy of that file, wanted on the disk. There is none here; 0x102 is answered with "failed"
 *
 * The two NV files have the ids 1 and 3 and need no opening. Anything else it opens by name is a new empty file in memory that
 * lasts as long as the modem runs; there are few of them and they are small. Nothing of Android's is looked up for such a name:
 * what the modem reads of the phone is the two files and nothing more. A name with a path of its own is refused.
 *
 * The facts are from a separate reader's page on the phone's own file service (docs/pixel10-modem.md). Nothing here says a name
 * or a byte of a file.
 */
#ifndef HAKIOS_S5400_RFS_H
#define HAKIOS_S5400_RFS_H

#include "hakios.modem_store.h"

#define S5400_RFS_MESSAGE       2112u
#define S5400_RFS_HEAD          8u
#define S5400_RFS_PIECE         2012u
#define S5400_RFS_GO_ON         0xffffffffu     /* as an offset: where the last exchange ended */

enum { RFS_DATA = 1, RFS_WANT = 2, RFS_STATUS = 3, RFS_OPEN = 4, RFS_CLOSE = 5, RFS_DO = 6, RFS_UNPROTECT = 7, RFS_PROTECT = 8,
	RFS_BACKUP = 0x101, RFS_BACKUP_SAY = 0x102 };
enum { RFS_READ = 1, RFS_WRITE = 2 };           /* of RFS_DO */
enum { RFS_GOOD = 0, RFS_CANNOT_OPEN = 1, RFS_CANNOT_READ = 3, RFS_CANNOT_WRITE = 4, RFS_WRONG = 6, RFS_NO_BACKUP = 7, RFS_END = 8 };

enum { RFS_ID_NV = 1, RFS_ID_NV_USER = 2, RFS_ID_NV_PROTECTED = 3, RFS_ID_FIRST = 4, RFS_ID_LAST = 1024 };

#define S5400_RFS_FILES         10u             /* the two NV files, then the others */
#define S5400_RFS_NAME          64u
#define S5400_RFS_OTHER         0x10000u        /* the most one of the others may be */

enum s5400_rfs_state { RFS_FREE, RFS_IDLE, RFS_OPENING, RFS_CLOSING, RFS_READING, RFS_WRITING };

struct s5400_rfs_file {
	uint8_t state;                          /* enum s5400_rfs_state */
	uint32_t id;
	struct modem_store store;
	uint32_t at, left, piece;               /* of the exchange that runs */
	uint32_t place;                         /* where the last one ended */
	uint8_t *coming;                        /* a write's pieces until the last: store.most bytes */
	uint32_t from, all;                     /* ... and what it was asked as */
	char name[S5400_RFS_NAME];              /* of the others */
};

struct s5400_rfs {
	struct s5400_rfs_file file[S5400_RFS_FILES];
	uint32_t asked, refused;
};

static inline uint32_t
s5400_rd(const uint8_t *p, uint32_t at)
{
	return (uint32_t)p[at] | (uint32_t)p[at + 1] << 8 | (uint32_t)p[at + 2] << 16 | (uint32_t)p[at + 3] << 24;
}

static inline void
s5400_wr(uint8_t *p, uint32_t at, uint32_t v)
{
	for (uint32_t i = 0; i < 4; i++) {
		p[at + i] = (uint8_t)(v >> 8 * i);
	}
}

/* the modem starts anew: nothing is open and nothing runs. What it wrote stays */
static inline void
s5400_rfs_restart(struct s5400_rfs *r)
{
	for (uint32_t i = 0; i < S5400_RFS_FILES; i++) {
		struct s5400_rfs_file *f = &r->file[i];

		f->left = f->place = 0;
		if (i < 2) {
			f->state = f->store.now != NULL ? RFS_IDLE : RFS_FREE;
			f->id = i == 0 ? RFS_ID_NV : RFS_ID_NV_PROTECTED;
			f->store.locked = i == 1;
		} else {
			f->state = RFS_FREE;
			f->id = 0;
		}
	}
}

static inline struct s5400_rfs_file *
s5400_rfs_file(struct s5400_rfs *r, uint32_t id)
{
	for (uint32_t i = 0; i < S5400_RFS_FILES; i++) {
		if (r->file[i].state != RFS_FREE && r->file[i].id == id) {
			return &r->file[i];
		}
	}
	return NULL;
}

/* an answer's head, its body's `words` begun; the message's length */
static inline uint32_t
s5400_rfs_say(uint8_t *out, uint32_t command, uint32_t transaction, uint32_t body)
{
	out[0] = (uint8_t)command;
	out[1] = (uint8_t)(command >> 8);
	out[2] = (uint8_t)transaction;
	out[3] = (uint8_t)(transaction >> 8);
	s5400_wr(out, 4, body);
	return S5400_RFS_HEAD + body;
}

static inline uint32_t
s5400_rfs_status(uint8_t *out, uint32_t transaction, uint32_t status, uint32_t id)
{
	s5400_wr(out, S5400_RFS_HEAD, status);
	s5400_wr(out, S5400_RFS_HEAD + 4, id);
	return s5400_rfs_say(out, RFS_STATUS, transaction, 8);
}

/* the next step of the exchange that runs in f: a piece asked for or given, or its end */
static inline uint32_t
s5400_rfs_go_on(struct s5400_rfs_file *f, uint32_t transaction, uint8_t *out)
{
	uint8_t *body = out + S5400_RFS_HEAD;
	bool reads = f->state == RFS_READING;

	if (f->left == 0) {
		bool good = reads || modem_store_write(&f->store, f->from, f->coming, f->all);

		f->state = RFS_IDLE;
		f->place = f->at;
		if (!reads && f->id == RFS_ID_NV_PROTECTED) {
			f->store.locked = true;         /* once for each time it asks */
		}
		return s5400_rfs_status(out, transaction, good ? RFS_GOOD : RFS_CANNOT_WRITE, f->id);
	}
	f->piece = f->left < S5400_RFS_PIECE ? f->left : S5400_RFS_PIECE;
	s5400_wr(body, 0, f->id);
	s5400_wr(body, 4, f->at);
	s5400_wr(body, 8, f->piece);
	if (!reads) {
		return s5400_rfs_say(out, RFS_WANT, transaction, 12);
	}
	if (!modem_store_read(&f->store, f->at, body + 12, f->piece)) {
		f->state = RFS_IDLE;
		return s5400_rfs_status(out, transaction, RFS_CANNOT_READ, f->id);
	}
	return s5400_rfs_say(out, RFS_DATA, transaction, 12 + f->piece);
}

/* a file by name: 0 in `status` and the file, to be confirmed by the modem */
static inline struct s5400_rfs_file *
s5400_rfs_open(struct s5400_rfs *r, uint32_t id, const uint8_t *name, uint32_t length, uint32_t *status)
{
	static const char *const nv[2] = { "nv_normal.bin", "nv_protected.bin" };
	struct s5400_rfs_file *f = s5400_rfs_file(r, id), *room = NULL;

	while (length > 0 && name[length - 1] == 0) {
		length--;
	}
	*status = RFS_GOOD;
	if (id == RFS_ID_NV || id == RFS_ID_NV_PROTECTED) {
		const char *right = nv[id == RFS_ID_NV ? 0 : 1];

		*status = f == NULL || f->state != RFS_IDLE || length != strlen(right) || memcmp(name, right, length) != 0 ? RFS_CANNOT_OPEN : RFS_GOOD;
		return f;
	}
	*status = RFS_CANNOT_OPEN;
	if (id < RFS_ID_FIRST || id > RFS_ID_LAST || f != NULL || length == 0 || length >= S5400_RFS_NAME || name[0] == '/' ||
	    memchr(name, 0, length) != NULL) {
		return NULL;
	}
	for (uint32_t i = 2; i < S5400_RFS_FILES; i++) {
		struct s5400_rfs_file *o = &r->file[i];

		if (o->store.now == NULL) {
			continue;                       /* the caller has no memory for so many */
		}
		if (strlen(o->name) == length && memcmp(o->name, name, length) == 0) {
			if (o->state != RFS_FREE) {
				return NULL;            /* open under another id */
			}
			room = o;
			break;
		}
		if (room == NULL && o->name[0] == 0) {
			room = o;
		}
	}
	if (room == NULL) {
		return NULL;
	}
	if (room->name[0] == 0) {
		memcpy(room->name, name, length);
		room->name[length] = 0;
	}
	room->id = id;
	room->place = 0;
	*status = RFS_GOOD;
	return room;
}

/*
 * A message of the modem's, n bytes, and what is to be sent back: its length in out (S5400_RFS_MESSAGE bytes), 0 for nothing.
 * Its numbers are checked against the message's own end and the file's.
 */
static inline uint32_t
s5400_rfs_message(struct s5400_rfs *r, const uint8_t *in, uint32_t n, uint8_t *out)
{
	const uint8_t *body = in + S5400_RFS_HEAD;
	uint32_t command, transaction, length, id, status;
	struct s5400_rfs_file *f;

	if (n < S5400_RFS_HEAD + 4) {
		return 0;
	}
	command = (uint32_t)(in[0] | in[1] << 8);
	transaction = (uint32_t)(in[2] | in[3] << 8);
	length = s5400_rd(in, 4);
	if (length > n - S5400_RFS_HEAD || length < 4) {
		return 0;
	}
	r->asked++;
	/* a receipt, a status and delivered data begin with the modem's own status; everything else with the file's id */
	if (command == RFS_DATA || command == RFS_WANT || command == RFS_STATUS) {
		bool good = s5400_rd(body, 0) == 0;
		uint8_t state;

		if (length < 8 || (f = s5400_rfs_file(r, s5400_rd(body, 4))) == NULL) {
			return 0;
		}
		state = f->state;
		if (command == RFS_STATUS && (state == RFS_OPENING || state == RFS_CLOSING)) {
			if ((state == RFS_OPENING) == good) {
				f->state = RFS_IDLE;
			} else if (f->id >= RFS_ID_FIRST) {
				f->state = RFS_FREE;
			} else {
				f->state = RFS_IDLE;    /* (the NV files are always there) */
			}
			return 0;
		}
		if ((command == RFS_DATA && state != RFS_READING) || (command == RFS_WANT && state != RFS_WRITING) || command == RFS_STATUS) {
			return 0;
		}
		if (!good) {
			f->state = RFS_IDLE;            /* it has given up */
			return 0;
		}
		if (command == RFS_WANT) {
			if (length < 12 || s5400_rd(body, 8) != f->piece || length - 12 < f->piece) {
				f->state = RFS_IDLE;
				r->refused++;
				return s5400_rfs_status(out, transaction, RFS_CANNOT_WRITE, f->id);
			}
			memcpy(f->coming + (f->at - f->from), body + 12, f->piece);
		}
		f->at += f->piece;
		f->left -= f->piece;
		return s5400_rfs_go_on(f, transaction, out);
	}
	id = s5400_rd(body, 0);
	if (command == RFS_OPEN) {
		uint32_t named = length >= 8 ? s5400_rd(body, 4) : 0;

		if (named == 0 || named > length - 8) {
			r->refused++;
			return s5400_rfs_status(out, transaction, RFS_CANNOT_OPEN, id);
		}
		f = s5400_rfs_open(r, id, body + 8, named, &status);
		if (status != RFS_GOOD) {
			r->refused++;
			return s5400_rfs_status(out, transaction, status, id);
		}
		f->state = RFS_OPENING;
		(void)s5400_rfs_status(out, transaction, RFS_GOOD, id);
		s5400_wr(out, S5400_RFS_HEAD + 8, f->store.size);
		return S5400_RFS_HEAD + 12;             /* (its length word says 8 all the same: so does Android's) */
	}
	f = s5400_rfs_file(r, id);
	if (command == RFS_BACKUP) {
		return 0;
	}
	if (command == RFS_BACKUP_SAY) {
		return s5400_rfs_status(out, transaction, RFS_NO_BACKUP, id);
	}
	if (f == NULL || f->state != RFS_IDLE) {
		r->refused++;
		return s5400_rfs_status(out, transaction, RFS_WRONG, id);
	}
	switch (command) {
	case RFS_CLOSE:
		f->state = RFS_CLOSING;
		return s5400_rfs_status(out, transaction, RFS_GOOD, id);
	case RFS_UNPROTECT:
	case RFS_PROTECT:
		if (id != RFS_ID_NV_PROTECTED) {
			break;
		}
		f->store.locked = command == RFS_PROTECT;
		return s5400_rfs_status(out, transaction, RFS_GOOD, id);
	case RFS_DO: {
		uint32_t at, count, kind;

		if (length < 16) {
			break;
		}
		at = s5400_rd(body, 4);
		count = s5400_rd(body, 8);
		kind = s5400_rd(body, 12);
		at = at == S5400_RFS_GO_ON ? f->place : at;
		if (kind == RFS_READ) {
			if (id >= RFS_ID_FIRST && at >= f->store.size) {
				return s5400_rfs_status(out, transaction, RFS_END, id);
			}
			if (at > f->store.size || count > f->store.size - at) {
				break;
			}
			f->state = RFS_READING;
		} else if (kind == RFS_WRITE) {
			if (f->store.locked) {
				r->refused++;
				return s5400_rfs_status(out, transaction, RFS_CANNOT_WRITE, id);
			}
			if (at > f->store.most || count > f->store.most - at) {
				break;
			}
			f->state = RFS_WRITING;
		} else {
			break;
		}
		f->at = f->from = at;
		f->left = f->all = count;
		return s5400_rfs_go_on(f, transaction, out);
	}
	default:
		break;
	}
	r->refused++;
	return s5400_rfs_status(out, transaction, RFS_WRONG, id);
}

#endif /* HAKIOS_S5400_RFS_H */
