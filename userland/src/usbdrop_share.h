/* SPDX-License-Identifier: MIT-0 */
/*
 * usbdrop_share.h: one space seen from two sides -- a folder on the phone (the Files app's "On My iPhone/HAKIOS") and the
 * FAT32 volume a computer gets over the USB cable. share_build() lays the folder out on an empty volume before the computer
 * sees it; share_sync() brings what the computer changed back into the folder, as often as asked. A file changed on both sides
 * since the build keeps the computer's bytes; one of the phone's that is not on the volume (left out by the build, or made
 * since) is never written over: the computer's of that name gets a number.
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
	uid_t           uid;
	gid_t           gid;
	void            (*changed)(void *ctx, const char *path);        /* a file new or changed in the folder */
	char            *(*name_nfc)(const char *name);                 /* composed characters, as Windows writes them; or NULL */
	struct share_item *items;
	size_t          n_items, cap_items;
	unsigned        skipped;                /* files a build left out: no room, or a name twice */
	unsigned        failed;                 /* entries the last sync could not bring over whole */
	int             fail_code;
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

/* ---- the folder onto the volume ---- */

/* UTF-8 to a FAT long name, what FAT does not take made an underscore; its length in units, 0: not to be had */
static inline size_t
share_utf16(const char *name, uint16_t out[256])
{
	const uint8_t *p = (const uint8_t *)name;
	size_t n = 0;

	while (*p != 0) {
		uint32_t c = *p++;
		int more = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : c >= 0xc0 ? 1 : 0;

		if (c >= 0x80) {
			c = more == 3 ? c & 7 : more == 2 ? c & 15 : more == 1 ? c & 31 : 0xfffd;
			for (; more > 0 && (*p & 0xc0) == 0x80; more--) {
				c = c << 6 | (*p++ & 0x3f);
			}
			if (more > 0 || c > 0x10ffff || (c >= 0xd800 && c < 0xe000)) {
				c = 0xfffd;
			}
		} else if (c < 0x20 || strchr("\"*:<>?\\|/", (int)c) != NULL) {
			c = '_';
		}
		if (n + 2 > 255) {
			return 0;
		}
		if (c >= 0x10000) {
			out[n++] = (uint16_t)(0xd800 + ((c - 0x10000) >> 10));
			out[n++] = (uint16_t)(0xdc00 + ((c - 0x10000) & 0x3ff));
		} else {
			out[n++] = (uint16_t)c;
		}
	}
	while (n > 0 && (out[n - 1] == ' ' || out[n - 1] == '.')) {
		out[--n] = '_';                 /* Windows cannot open a name that ends so */
		break;
	}
	return n;
}

static inline void
share_put16(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
}

static inline void
share_put32(uint8_t *p, uint32_t v)
{
	share_put16(p, v);
	share_put16(p + 2, v >> 16);
}

/* n clusters in a row, chained; 0: there are not so many */
static inline uint32_t
share_alloc(struct share *s, uint32_t n)
{
	uint32_t first = s->next;

	if (n == 0 || n > s->v.cluster_count + 2 - s->next) {
		return 0;
	}
	for (uint32_t i = 0; i < n; i++) {
		s->fat[first + i] = i + 1 < n ? first + i + 1 : 0x0fffffffu;
	}
	s->next += n;
	return first;
}

static inline uint64_t
share_at(const struct share *s, uint32_t cluster)
{
	return s->v.data_at + (uint64_t)(cluster - 2) * s->v.cluster_bytes;
}

struct share_dir {
	uint8_t         *e;
	size_t          len, cap;
};

static inline uint8_t *
share_room(struct share_dir *d, size_t entries)
{
	if (d->len + entries * 32 > d->cap) {
		size_t cap = (d->len + entries * 32) * 2 + 4096;
		uint8_t *p = realloc(d->e, cap);

		if (p == NULL) {
			return NULL;
		}
		memset(p + d->len, 0, cap - d->len);
		d->e = p;
		d->cap = cap;
	}
	d->len += entries * 32;
	return d->e + d->len - entries * 32;
}

static inline void
share_entry(uint8_t *e, const char name[11], uint8_t attr, uint32_t cluster, uint32_t size, time_t when)
{
	struct tm t;

	memcpy(e, name, 11);
	e[11] = attr;
	if (localtime_r(&when, &t) != NULL && t.tm_year >= 80 && t.tm_year < 208) {
		uint32_t clock = (uint32_t)(t.tm_hour << 11 | t.tm_min << 5 | t.tm_sec / 2);
		uint32_t date = (uint32_t)((t.tm_year - 80) << 9 | (t.tm_mon + 1) << 5 | t.tm_mday);

		share_put16(e + 14, clock);
		share_put16(e + 16, date);
		share_put16(e + 18, date);
		share_put16(e + 22, clock);
		share_put16(e + 24, date);
	}
	share_put16(e + 20, cluster >> 16);
	share_put16(e + 26, cluster);
	share_put32(e + 28, size);
}

/* a long name's entries and the short one behind them; the short name is a number, unique on the volume */
static inline int
share_named(struct share *s, struct share_dir *d, const uint16_t *name, size_t units, uint8_t attr, uint32_t cluster, uint32_t size, time_t when)
{
	static const uint8_t at[13] = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 };
	size_t pieces = (units + 12) / 13;
	uint8_t *e = share_room(d, pieces + 1), sum;
	char brief[16];

	if (e == NULL) {
		return -1;
	}
	snprintf(brief, sizeof(brief), "HK%06X   ", (unsigned)(++s->serial & 0xffffff));
	sum = fatdrop_sum((const uint8_t *)brief);
	for (size_t k = pieces; k > 0; k--, e += 32) {
		e[0] = (uint8_t)(k | (k == pieces ? 0x40 : 0));
		e[11] = 0x0f;
		e[13] = sum;
		for (size_t i = 0; i < 13; i++) {
			size_t u = (k - 1) * 13 + i;

			share_put16(e + at[i], u < units ? name[u] : u == units ? 0 : 0xffff);
		}
	}
	share_entry(e, brief, attr, cluster, size, when);
	return 0;
}

/* a file's bytes into clusters of its own; what was read, and its hash */
static inline int
share_put_file(struct share *s, const char *full, uint64_t size, uint32_t *cluster, uint32_t *got, uint64_t *hash)
{
	uint32_t n = (uint32_t)((size + s->v.cluster_bytes - 1) / s->v.cluster_bytes);
	int fd = open(full, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
	uint64_t done = 0;

	*cluster = 0;
	*got = 0;
	*hash = SHARE_HASH0;
	if (fd < 0 || (n != 0 && (*cluster = share_alloc(s, n)) == 0)) {
		if (fd >= 0) {
			close(fd);
		}
		return -1;
	}
	while (done < size) {
		size_t want = size - done < SHARE_BUF ? (size_t)(size - done) : SHARE_BUF, have = 0;
		ssize_t r = 0;

		/* whole buffers, so that the hash is cut the same way on both sides */
		while (have < want && (r = read(fd, s->buf + have, want - have)) > 0) {
			have += (size_t)r;
		}
		if (have != want || s->write(s->ctx, share_at(s, *cluster) + done, s->buf, have) != 0) {
			close(fd);
			s->next = *cluster;     /* nothing else was given out since: no chain without a file */
			return -1;              /* it changed under our hands, or cannot be read */
		}
		*hash = share_hash(*hash, s->buf, have);
		done += have;
	}
	close(fd);
	*got = (uint32_t)size;
	return 0;
}

static inline int
share_put_dir(struct share *s, const char *path, const char *host, uint32_t cluster, uint32_t parent, int depth)
{
	char full[PATH_MAX], sub_path[PATH_MAX], sub_host[PATH_MAX];
	struct share_dir d = { 0 };
	struct dirent *de;
	DIR *dir;
	int result = -1;
	uint8_t *e;

	if (!share_join(full, sizeof(full), s->folder, host) || (dir = opendir(full)) == NULL) {
		return -1;
	}
	if (depth == 0) {
		if ((e = share_room(&d, 1)) == NULL) {
			goto out;
		}
		memcpy(e, "HAKIOS     \x08", 12);
	} else {
		if ((e = share_room(&d, 2)) == NULL) {
			goto out;
		}
		share_entry(e, ".          ", 0x10, cluster, 0, time(NULL));
		share_entry(e + 32, "..         ", 0x10, parent, 0, time(NULL));     /* 0 when that is the root */
	}
	while ((de = readdir(dir)) != NULL) {
		uint16_t units[256];
		char name[800];
		struct stat st;
		struct share_item *it;
		char *nfc;
		size_t n;

		if (de->d_name[0] == '.' || !share_join(sub_host, sizeof(sub_host), host, de->d_name) ||
		    !share_join(full, sizeof(full), s->folder, sub_host) || lstat(full, &st) != 0 ||
		    (!S_ISREG(st.st_mode) && !(S_ISDIR(st.st_mode) && depth + 1 < SHARE_DEPTH))) {
			continue;
		}
		nfc = s->name_nfc != NULL ? s->name_nfc(de->d_name) : NULL;
		n = share_utf16(nfc != NULL ? nfc : de->d_name, units);
		free(nfc);
		if (n == 0) {
			s->skipped++;
			continue;
		}
		fatdrop_utf8(units, n, name, sizeof(name));
		if (!share_join(sub_path, sizeof(sub_path), path, name) || share_taken(s, sub_path, false)) {
			s->skipped++;
			continue;
		}
		if (S_ISDIR(st.st_mode)) {
			uint32_t c = share_alloc(s, 1);

			if (c == 0) {
				s->skipped++;
				continue;
			}
			if (share_add(s, sub_path, sub_host, true) == NULL ||
			    share_named(s, &d, units, n, 0x10, c, 0, st.st_mtime) != 0 ||
			    share_put_dir(s, sub_path, sub_host, c, depth == 0 ? 0 : cluster, depth + 1) != 0) {
				goto out;
			}
		} else {
			uint32_t c, got;
			uint64_t hash;

			if ((uint64_t)st.st_size > s->budget || st.st_size > 0xffffffffll ||
			    share_put_file(s, full, (uint64_t)st.st_size, &c, &got, &hash) != 0) {
				s->skipped++;
				continue;
			}
			s->budget -= (uint64_t)st.st_size;
			if ((it = share_add(s, sub_path, sub_host, false)) == NULL ||
			    share_named(s, &d, units, n, 0x20, c, got, st.st_mtime) != 0) {
				goto out;
			}
			it->hash = hash;
			it->size = got;
		}
	}
	/* the directory's own clusters: the first is given, more are chained to it */
	for (size_t at = 0;; ) {
		uint8_t *whole = calloc(1, s->v.cluster_bytes);
		size_t n = d.len - at < s->v.cluster_bytes ? d.len - at : s->v.cluster_bytes;
		uint32_t next;

		if (whole == NULL) {
			goto out;
		}
		memcpy(whole, d.e + at, n);
		next = s->write(s->ctx, share_at(s, cluster), whole, s->v.cluster_bytes);
		free(whole);
		if (next != 0) {
			goto out;
		}
		at += n;
		if (at >= d.len) {
			break;
		}
		if ((next = share_alloc(s, 1)) == 0) {
			goto out;
		}
		s->fat[cluster] = next;
		cluster = next;
	}
	result = 0;
out:
	closedir(dir);
	free(d.e);
	return result;
}

/* the folder onto the volume, which has just been formatted and is nobody else's; -1: it could not, format it again */
static inline int
share_build(struct share *s)
{
	uint8_t info[512];
	uint64_t fat_bytes;
	int result = -1;

	share_forget(s);
	s->skipped = 0;
	s->next = 3;
	if (fatdrop_open(&s->v, s->read, s->ctx, s->volume_bytes) != 0 || s->v.root_cluster != 2) {
		return -1;
	}
	fat_bytes = ((uint64_t)s->v.cluster_count + 2) * 4;
	if ((s->fat = calloc(1, (size_t)fat_bytes)) == NULL) {
		return -1;
	}
	s->fat[0] = 0x0ffffff8u;
	s->fat[1] = s->fat[2] = 0x0fffffffu;
	if (share_put_dir(s, "", "", 2, 0, 0) == 0 && s->read(s->ctx, 512, info, sizeof(info)) == 0) {
		/* both FATs lie between the reserved sectors and the data */
		uint64_t each = (s->v.data_at - s->v.fat_at) / 2, used = (uint64_t)s->next * 4;

		share_put32(info + 488, s->v.cluster_count + 2 - s->next);
		share_put32(info + 492, s->next < s->v.cluster_count + 2 ? s->next : 0xffffffffu);
		if (s->write(s->ctx, s->v.fat_at, s->fat, (size_t)used) == 0 &&      /* (little endian, as this machine is) */
		    s->write(s->ctx, s->v.fat_at + each, s->fat, (size_t)used) == 0 &&
		    s->write(s->ctx, 512, info, sizeof(info)) == 0) {
			result = 0;
		}
	}
	free(s->fat);
	s->fat = NULL;
	return result;
}

/* ---- the volume back into the folder ---- */

struct share_walk {
	struct share    *s;
	const char      *path, *host;
	int             depth;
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
share_other_name(const struct share *s, char *host, size_t cap, char *full, size_t full_cap)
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

		if (len < 0 || (size_t)len >= cap || !share_join(full, full_cap, s->folder, host)) {
			return false;
		}
		if (lstat(full, &st) != 0) {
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
	char path[PATH_MAX], host[PATH_MAX], full[PATH_MAX], temp[PATH_MAX];
	struct share_item *it;
	struct share_sink k = { SHARE_HASH0, -1 };
	struct stat st;
	int r;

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
	    !share_join(full, sizeof(full), s->folder, host) || !share_join(temp, sizeof(temp), s->folder, SHARE_TEMP)) {
		return 0;
	}
	if (f->attr & 0x10) {
		struct share_walk sub = { s, path, host, w->depth + 1 };

		if (sub.depth >= SHARE_DEPTH) {
			return 0;
		}
		if (it == NULL) {
			if (mkdir(full, 0755) == 0) {
				if (lchown(full, s->uid, s->gid) != 0) {
					return -2;
				}
			} else if (errno != EEXIST || lstat(full, &st) != 0 || !S_ISDIR(st.st_mode)) {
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
	if ((r = fatdrop_extract(&s->v, f, share_sink, &k, s->buf, sizeof(s->buf))) != 0) {
		return r;
	}
	if (it != NULL && it->size == f->size && it->hash == k.hash) {
		return 0;
	}
	/* in the folder but not on the volume: the phone's own, and not to be lost. (With the same letters in another case it is
	 * the volume's after all, renamed there, where the folder does not tell the case.) */
	if (it == NULL && lstat(full, &st) == 0 && !share_taken(s, host, true) && !share_other_name(s, host, sizeof(host), full, sizeof(full))) {
		return -2;
	}
	(void)unlink(temp);
	k.hash = SHARE_HASH0;
	if ((k.fd = open(temp, O_CREAT | O_EXCL | O_WRONLY | O_NOFOLLOW | O_CLOEXEC, 0644)) < 0) {
		return -2;
	}
	r = fatdrop_extract(&s->v, f, share_sink, &k, s->buf, sizeof(s->buf));
	if (fchown(k.fd, s->uid, s->gid) != 0 && r == 0) {
		r = -2;
	}
	if (close(k.fd) != 0 || r != 0 || rename(temp, full) != 0) {
		(void)unlink(temp);
		return r != 0 ? r : -2;
	}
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
	int r = share_take_one(ctx, f);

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
share_sync(struct share *s, bool (*still)(void *ctx))
{
	struct share_walk w = { s, "", "", 0 };
	char full[PATH_MAX];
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

		if (it->seen || !share_join(full, sizeof(full), s->folder, it->host)) {
			continue;
		}
		if (it->dir) {
			(void)rmdir(full);      /* stays when the phone has put something into it */
		} else if (lstat(full, &st) == 0 && S_ISREG(st.st_mode) && (uint64_t)st.st_size == it->size) {
			char other[PATH_MAX];
			struct stat is;
			bool renamed = false;

			/* only the case of its letters changed, in a folder that does not tell: the file is there under its new name */
			for (size_t j = 0; j < s->n_items && !renamed; j++) {
				renamed = s->items[j].seen && strcasecmp(s->items[j].host, it->host) == 0 &&
				    share_join(other, sizeof(other), s->folder, s->items[j].host) && lstat(other, &is) == 0 &&
				    is.st_ino == st.st_ino && is.st_dev == st.st_dev;
			}
			if (!renamed) {
				(void)unlink(full);     /* (another size: changed on the phone meanwhile, and kept) */
			}
		}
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

#endif /* _USBDROP_SHARE_H_ */
