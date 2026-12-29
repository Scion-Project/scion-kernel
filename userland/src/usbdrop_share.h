/* SPDX-License-Identifier: MIT-0 */
/*
 * usbdrop_share.h: one space seen from two sides -- a folder on the phone (the Files app's "On My iPhone/HAKIOS") and the
 * FAT32 volume a computer gets over the USB cable. share_build() lays the folder out on an empty volume before the computer
 * sees it; share_sync() brings what the computer changed back into the folder, as often as asked. A file changed on both sides
 * since the build keeps the computer's bytes; one of the phone's that is not on the volume (left out by the build, or made
 * since) is never written over: the computer's of that name gets a number.
 * It runs as root in a folder that others can write to, so everything is done from the open folder down, a component at a time
 * and never through a link (share_parent()); the volume is a computer's, so what one sync takes from it is bounded.
 * usbdropd.c runs it over kern.hakios.usb_msc_data; tools/usbdrop_share_test.c over an image file.
 */
#ifndef _USBDROP_SHARE_H_
#define _USBDROP_SHARE_H_

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "fatdrop.h"

#define SHARE_DEPTH     16
#define SHARE_BUF       (256u * 1024u)
#define SHARE_TEMP      ".usbdrop-part"
#define SHARE_ENTRIES   32768u                  /* the most entries one sync looks at: a damaged volume can name the same ones for ever */

struct share_item {
	char            *path;                  /* on the volume */
	char            *host;                  /* below the folder: the same, but for characters FAT does not take */
	uint64_t        hash;
	uint32_t        size;
	bool            dir, seen;
};

struct share {
	fatdrop_read_fn read;
	int             (*write)(void *ctx, uint64_t offset, const void *from, size_t len);
	void            *ctx;
	uint64_t        volume_bytes, budget;   /* budget: the most a build puts on the volume */
	const char      *folder;
	int             root;                   /* the folder, open while share_build() or share_sync() runs */
	uid_t           uid;
	gid_t           gid;
	void            (*changed)(void *ctx, const char *path);        /* a file new or changed in the folder */
	char            *(*name_nfc)(const char *name);                 /* composed characters, as Windows writes them; or NULL */
	struct share_item *items;
	size_t          n_items, cap_items;
	unsigned        skipped;                /* files a build left out: no room, or a name twice */
	unsigned        failed;                 /* entries the last sync could not bring over whole */
	int             fail_code;
	uint32_t        room_entries;           /* what this sync may still take */
	uint64_t        room_bytes;
	bool            again;                  /* a name changed its kind: what has it now is for another sync */
	/* a build's */
	struct fatdrop  v;
	uint32_t        *fat, next, serial;
	uint8_t         buf[SHARE_BUF];
};

static inline uint64_t
share_hash(uint64_t h, const uint8_t *p, size_t n)
{
	/* FNV-1a's step over eight bytes at a time, folded: for telling a changed file, not for keeping one out */
	for (; n >= 8; p += 8, n -= 8) {
		uint64_t w;

		memcpy(&w, p, 8);
		h = (h ^ w) * 0x100000001b3ull;
		h ^= h >> 29;
	}
	for (; n != 0; p++, n--) {
		h = (h ^ *p) * 0x100000001b3ull;
	}
	return h;
}
#define SHARE_HASH0     0xcbf29ce484222325ull

static inline struct share_item *
share_find(struct share *s, const char *path)
{
	for (size_t i = 0; i < s->n_items; i++) {
		if (strcmp(s->items[i].path, path) == 0) {
			return &s->items[i];
		}
	}
	return NULL;
}

/* does something on the volume have this path (host: this place in the folder), whatever the case of its letters? */
static inline bool
share_taken(const struct share *s, const char *path, bool host)
{
	for (size_t i = 0; i < s->n_items; i++) {
		if (strcasecmp(host ? s->items[i].host : s->items[i].path, path) == 0) {
			return true;
		}
	}
	return false;
}

static inline struct share_item *
share_add(struct share *s, const char *path, const char *host, bool dir)
{
	struct share_item *it;

	if (s->n_items == s->cap_items) {
		size_t cap = s->cap_items != 0 ? s->cap_items * 2 : 64;
		void *p = realloc(s->items, cap * sizeof(*it));

		if (p == NULL) {
			return NULL;
		}
		s->items = p;
		s->cap_items = cap;
	}
	it = &s->items[s->n_items];
	memset(it, 0, sizeof(*it));
	it->path = strdup(path);
	it->host = strdup(host);
	it->dir = dir;
	it->seen = true;
	if (it->path == NULL || it->host == NULL) {
		free(it->path);
		free(it->host);
		return NULL;
	}
	s->n_items++;
	return it;
}

static inline void
share_forget(struct share *s)
{
	for (size_t i = 0; i < s->n_items; i++) {
		free(s->items[i].path);
		free(s->items[i].host);
	}
	free(s->items);
	s->items = NULL;
	s->n_items = s->cap_items = 0;
}

static inline bool
share_join(char *out, size_t cap, const char *a, const char *b)
{
	int n = a[0] != 0 ? snprintf(out, cap, "%s/%s", a, b) : snprintf(out, cap, "%s", b);

	return n > 0 && (size_t)n < cap;
}

/* the folder, for s->root; it has to be a directory of its owner's (s->uid), not a link to somebody else's */
static inline int
share_open_root(struct share *s)
{
	struct stat st;

	s->root = open(s->folder, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
	if (s->root >= 0 && (fstat(s->root, &st) != 0 || st.st_uid != s->uid)) {
		close(s->root);
		s->root = -1;
	}
	return s->root < 0 ? -1 : 0;
}

/* the directory that holds host, open, and *last, host's last component; -1: something on the way is no directory (or a link) */
static inline int
share_parent(const struct share *s, const char *host, const char **last)
{
	int fd = openat(s->root, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);

	for (const char *slash; fd >= 0 && (slash = strchr(host, '/')) != NULL; host = slash + 1) {
		char part[PATH_MAX];
		int next = -1;

		if ((size_t)(slash - host) < sizeof(part)) {
			memcpy(part, host, (size_t)(slash - host));
			part[slash - host] = 0;
			next = openat(fd, part, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
		}
		close(fd);
		fd = next;
	}
	*last = host;
	return fd;
}

#include "usbdrop_build.h"       /* the folder onto the volume: share_build() */

/* ---- the volume back into the folder ---- */

struct share_walk {
	struct share    *s;
	const char      *path, *host;
	int             depth;
	uint32_t        cluster;                /* the directory's first */
	const struct share_walk *up;
};

struct share_sink {
	uint64_t        hash;
	int             fd;
};

static inline int
share_sink(void *ctx, const void *data, size_t len)
{
	struct share_sink *k = ctx;

	k->hash = share_hash(k->hash, data, len);
	for (size_t put = 0; k->fd >= 0 && put < len;) {
		ssize_t n = write(k->fd, (const uint8_t *)data + put, len - put);

		if (n <= 0) {
			return -2;
		}
		put += (size_t)n;
	}
	return 0;
}

/* a new file's place in the folder is another's, which the volume does not have: "name 2.ext", and so on. false: none is free */
static inline bool
share_other_name(char *host, size_t cap, int in, const char **last)
{
	char plain[PATH_MAX];
	const char *base, *dot;
	struct stat st;

	snprintf(plain, sizeof(plain), "%s", host);
	base = strrchr(plain, '/') != NULL ? strrchr(plain, '/') + 1 : plain;
	dot = strrchr(base, '.');
	if (dot == NULL || dot == base) {
		dot = base + strlen(base);
	}
	for (int n = 2; n < 1000; n++) {
		int len = snprintf(host, cap, "%.*s %d%s", (int)(dot - plain), plain, n, dot);

		if (len < 0 || (size_t)len >= cap) {
			return false;
		}
		*last = host + (base - plain);
		if (fstatat(in, *last, &st, AT_SYMLINK_NOFOLLOW) != 0) {
			return errno == ENOENT;
		}
	}
	return false;
}

static inline int share_take(void *ctx, const struct fatdrop_file *f);

/*
 * One entry of the volume. (A file's hash does not depend on the pieces it is read in: they are whole clusters, multiples
 * of the eight bytes share_hash() takes at once, but for the file's end, which is the end on both sides.)
 */
static inline int
share_take_one(void *ctx, const struct fatdrop_file *f)
{
	struct share_walk *w = ctx;
	struct share *s = w->s;
	char path[PATH_MAX], host[PATH_MAX], full[PATH_MAX];
	const char *last;
	struct share_item *it;
	struct share_sink k = { SHARE_HASH0, -1 };
	struct stat st;
	int r, in;

	if (f->name[0] == 0 || f->name[0] == '.' || strchr(f->name, '/') != NULL || (f->attr & 0x06) == 0x06 ||
	    !share_join(path, sizeof(path), w->path, f->name)) {
		return 0;                       /* the computer's own (System Volume Information), or no name for a file here */
	}
	it = share_find(s, path);
	if (it != NULL && it->dir != ((f->attr & 0x10) != 0)) {
		s->again = true;
		return 0;                       /* a file became a directory or back: the next sync, when the old one is gone */
	}
	if (!share_join(host, sizeof(host), w->host, f->name) || (it != NULL && snprintf(host, sizeof(host), "%s", it->host) < 0) ||
	    !share_join(full, sizeof(full), s->folder, host)) {
		return 0;
	}
	if (f->attr & 0x10) {
		struct share_walk sub = { s, path, host, w->depth + 1, f->first_cluster, w };

		if (sub.depth >= SHARE_DEPTH) {
			return 0;
		}
		for (const struct share_walk *up = w; up != NULL; up = up->up) {
			if (up->cluster == sub.cluster && sub.cluster != 0) {
				return -1;      /* a directory inside itself */
			}
		}
		if (it == NULL) {
			if ((in = share_parent(s, host, &last)) < 0) {
				return -2;
			}
			if (mkdirat(in, last, 0755) == 0) {
				r = fchownat(in, last, s->uid, s->gid, AT_SYMLINK_NOFOLLOW);
			} else {
				r = errno == EEXIST && fstatat(in, last, &st, AT_SYMLINK_NOFOLLOW) == 0 && S_ISDIR(st.st_mode) ? 0 : -1;
			}
			close(in);
			if (r != 0) {
				return -2;
			}
			if (share_add(s, path, host, true) == NULL) {
				return -2;
			}
		} else {
			it->seen = true;
		}
		return f->first_cluster == 0 ? 0 : fatdrop_list(&s->v, f->first_cluster, share_take, &sub);
	}
	if (it != NULL) {
		it->seen = true;
	}
	if (f->size > s->room_bytes) {
		return -1;                      /* the volume cannot hold so much: files that share their clusters */
	}
	s->room_bytes -= f->size;
	if ((r = fatdrop_extract(&s->v, f, share_sink, &k, s->buf, sizeof(s->buf))) != 0) {
		return r;
	}
	if (it != NULL && it->size == f->size && it->hash == k.hash) {
		return 0;
	}
	/* in the folder but not on the volume: the phone's own, and not to be lost. (With the same letters in another case it is
	 * the volume's after all, renamed there, where the folder does not tell the case.) */
	if ((in = share_parent(s, host, &last)) < 0) {
		return -2;
	}
	if (it == NULL && fstatat(in, last, &st, AT_SYMLINK_NOFOLLOW) == 0 && !share_taken(s, host, true) &&
	    (!share_other_name(host, sizeof(host), in, &last) || !share_join(full, sizeof(full), s->folder, host))) {
		close(in);
		return -2;
	}
	(void)unlinkat(s->root, SHARE_TEMP, 0);
	k.hash = SHARE_HASH0;
	if ((k.fd = openat(s->root, SHARE_TEMP, O_CREAT | O_EXCL | O_WRONLY | O_NOFOLLOW | O_CLOEXEC, 0644)) < 0) {
		close(in);
		return -2;
	}
	r = fatdrop_extract(&s->v, f, share_sink, &k, s->buf, sizeof(s->buf));
	if (fchown(k.fd, s->uid, s->gid) != 0 && r == 0) {
		r = -2;
	}
	if (close(k.fd) != 0 || r != 0 || renameat(s->root, SHARE_TEMP, in, last) != 0) {
		(void)unlinkat(s->root, SHARE_TEMP, 0);
		close(in);
		return r != 0 ? r : -2;
	}
	close(in);
	if (it == NULL && (it = share_add(s, path, host, false)) == NULL) {
		return -2;
	}
	it->hash = k.hash;
	it->size = f->size;
	if (s->changed != NULL) {
		s->changed(s->ctx, full);
	}
	return 0;
}

/* what cannot be brought over (cut off in the middle, no room) is counted, and does not keep the rest from it */
static inline int
share_take(void *ctx, const struct fatdrop_file *f)
{
	struct share *s = ((struct share_walk *)ctx)->s;
	int r;

	if (s->room_entries == 0) {
		s->failed++;
		s->fail_code = -1;
		return -1;
	}
	s->room_entries--;
	r = share_take_one(ctx, f);
	if (r != 0) {
		s->failed++;
		s->fail_code = r;
	}
	return 0;
}

/*
 * 0: the folder has what the volume has. 1: almost, call it again. -1: the volume does not read as whole (the computer is at
 * work on it), -2: the folder could not be written; what is whole is there then, s->failed entries are not, and nothing
 * is deleted. still() says whether the computer has left the volume alone since.
 */
static inline int
share_sync_open(struct share *s, bool (*still)(void *ctx))
{
	struct share_walk w = { s, "", "", 0, 0, NULL };
	size_t keep = 0;
	int r;

	if (fatdrop_open(&s->v, s->read, s->ctx, s->volume_bytes) != 0) {
		return -1;
	}
	for (size_t i = 0; i < s->n_items; i++) {
		s->items[i].seen = false;
	}
	s->failed = 0;
	s->fail_code = 0;
	s->again = false;
	s->room_entries = SHARE_ENTRIES;
	/* (a few times what fits: files whose copying was cut off say a size that they do not have) */
	s->room_bytes = 4 * (uint64_t)s->v.cluster_count * s->v.cluster_bytes;
	w.cluster = s->v.root_cluster;
	r = fatdrop_list(&s->v, 0, share_take, &w);
	if (r != 0 || s->failed != 0) {
		return r != 0 ? r : s->fail_code;
	}
	if (still != NULL && !still(s->ctx)) {
		return -1;
	}
	/* what the computer deleted: the last first, so that a directory comes after what was in it */
	for (size_t i = s->n_items; i-- > 0;) {
		struct share_item *it = &s->items[i];
		struct stat st;
		const char *last;
		int in;

		if (it->seen || (in = share_parent(s, it->host, &last)) < 0) {
			continue;
		}
		if (it->dir) {
			(void)unlinkat(in, last, AT_REMOVEDIR); /* stays when the phone has put something into it */
		} else if (fstatat(in, last, &st, AT_SYMLINK_NOFOLLOW) == 0 && S_ISREG(st.st_mode) && (uint64_t)st.st_size == it->size) {
			struct stat is;
			bool renamed = false;

			/* only the case of its letters changed, in a folder that does not tell: the file is there under its new name */
			for (size_t j = 0; j < s->n_items && !renamed; j++) {
				const char *name;
				int at;

				if (!s->items[j].seen || strcasecmp(s->items[j].host, it->host) != 0 ||
				    (at = share_parent(s, s->items[j].host, &name)) < 0) {
					continue;
				}
				renamed = fstatat(at, name, &is, AT_SYMLINK_NOFOLLOW) == 0 && is.st_ino == st.st_ino && is.st_dev == st.st_dev;
				close(at);
			}
			if (!renamed) {
				(void)unlinkat(in, last, 0);    /* (another size: changed on the phone meanwhile, and kept) */
			}
		}
		close(in);
	}
	for (size_t i = 0; i < s->n_items; i++) {
		if (s->items[i].seen) {
			s->items[keep++] = s->items[i];
		} else {
			free(s->items[i].path);
			free(s->items[i].host);
		}
	}
	s->n_items = keep;
	return s->again ? 1 : 0;
}

static inline int
share_sync(struct share *s, bool (*still)(void *ctx))
{
	int r;

	if (share_open_root(s) != 0) {
		return -2;
	}
	r = share_sync_open(s, still);
	close(s->root);
	return r;
}

#endif /* _USBDROP_SHARE_H_ */
