/* SPDX-License-Identifier: MIT-0 */
/*
 * ipazip.h: the application bundle out of an .ipa (a ZIP file), for usbdropd.c; tools/ipazip_test.c checks it on the build
 * machine. It runs as root on a file from anywhere, so the archive is not trusted: every offset is checked against the file,
 * every path is walked a component at a time without following links, links are made last and may not lead out of the
 * bundle, and a file is only good with its size and its CRC. The format: PKWARE's APPNOTE.TXT. No ZIP64: 4 GB is the limit.
 */
#ifndef _IPAZIP_H_
#define _IPAZIP_H_

#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <zlib.h>

#define IPAZIP_BUF      (256u * 1024u)
#define IPAZIP_DEPTH    64                      /* directories in one another; tree_at.h has to be able to delete them */

struct ipazip {
	int             fd;
	uint64_t        size;
	uint8_t         *dir;                   /* the central directory */
	uint32_t        dir_len, entries;
	char            app[256];               /* "Name.app" */
	char            error[200];
};

struct ipazip_entry {
	uint32_t        crc, packed, bytes, at, mode;   /* mode: Unix, 0 when the archive has none */
	uint16_t        flags, method, name_len;
	const char      *name;                  /* not terminated */
};

static inline uint32_t ipazip_le16(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8; }
static inline uint32_t ipazip_le32(const uint8_t *p) { return ipazip_le16(p) | ipazip_le16(p + 2) << 16; }

static int __attribute__((format(printf, 2, 3)))
ipazip_fail(struct ipazip *z, const char *format, ...)
{
	va_list ap;

	va_start(ap, format);
	vsnprintf(z->error, sizeof(z->error), format, ap);
	va_end(ap);
	return -1;
}

static inline int
ipazip_pread(struct ipazip *z, uint64_t at, void *to, size_t len)
{
	if (at > z->size || len > z->size - at) {
		return ipazip_fail(z, "the archive is cut short");
	}
	for (size_t got = 0; got < len;) {
		ssize_t n = pread(z->fd, (uint8_t *)to + got, len - got, (off_t)(at + got));

		if (n <= 0) {
			return ipazip_fail(z, "reading the archive: %s", n < 0 ? strerror(errno) : "it got shorter");
		}
		got += (size_t)n;
	}
	return 0;
}

/* the entry at *at of the directory, and *at past it; false: there is none whole */
static inline bool
ipazip_next(const struct ipazip *z, uint32_t *at, struct ipazip_entry *e)
{
	const uint8_t *p = z->dir + *at;
	uint32_t room = z->dir_len - *at, len;

	if (room < 46 || ipazip_le32(p) != 0x02014b50u) {
		return false;
	}
	len = 46 + ipazip_le16(p + 28) + ipazip_le16(p + 30) + ipazip_le16(p + 32);
	if (len > room) {
		return false;
	}
	e->flags = (uint16_t)ipazip_le16(p + 8);
	e->method = (uint16_t)ipazip_le16(p + 10);
	e->crc = ipazip_le32(p + 16);
	e->packed = ipazip_le32(p + 20);
	e->bytes = ipazip_le32(p + 24);
	e->name_len = (uint16_t)ipazip_le16(p + 28);
	e->mode = p[5] == 3 || p[5] == 19 ? ipazip_le32(p + 38) >> 16 : 0;      /* made on Unix, or on a Mac */
	e->at = ipazip_le32(p + 42);
	e->name = (const char *)p + 46;
	*at += len;
	return true;
}

static inline void
ipazip_close(struct ipazip *z)
{
	free(z->dir);
	z->dir = NULL;
}

/* 0, and z->app; -1 and z->error, with nothing to close */
static inline int
ipazip_open(struct ipazip *z, int fd)
{
	struct stat st;
	uint8_t *tail, end[22];
	uint32_t tail_len, at = 0;
	int64_t i;

	memset(z, 0, sizeof(*z));
	z->fd = fd;
	if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 22) {
		return ipazip_fail(z, "not a ZIP archive");
	}
	z->size = (uint64_t)st.st_size;
	tail_len = z->size < 65557 ? (uint32_t)z->size : 65557;
	if ((tail = malloc(tail_len)) == NULL) {
		return ipazip_fail(z, "no memory");
	}
	if (ipazip_pread(z, z->size - tail_len, tail, tail_len) != 0) {
		free(tail);
		return -1;
	}
	/* the end record lies before a comment that fills the rest of the file exactly */
	for (i = (int64_t)tail_len - 22; i >= 0; i--) {
		if (ipazip_le32(tail + i) == 0x06054b50u && ipazip_le16(tail + i + 20) == tail_len - (uint32_t)i - 22) {
			break;
		}
	}
	if (i >= 0) {
		memcpy(end, tail + i, sizeof(end));
	}
	free(tail);
	if (i < 0) {
		return ipazip_fail(z, "not a whole ZIP archive");
	}
	z->entries = ipazip_le16(end + 10);
	z->dir_len = ipazip_le32(end + 12);
	if (ipazip_le16(end + 4) != 0 || ipazip_le16(end + 6) != 0 || ipazip_le16(end + 8) != z->entries || z->entries == 0xffff ||
	    z->dir_len > 64u << 20) {
		return ipazip_fail(z, "a ZIP archive of a kind not supported (split, or ZIP64)");
	}
	if ((z->dir = malloc(z->dir_len + 1u)) == NULL) {
		return ipazip_fail(z, "no memory");
	}
	if (ipazip_pread(z, ipazip_le32(end + 16), z->dir, z->dir_len) != 0) {
		ipazip_close(z);
		return -1;
	}
	for (uint32_t n = 0; n < z->entries; n++) {
		struct ipazip_entry e;
		const char *slash;
		size_t len;

		if (!ipazip_next(z, &at, &e)) {
			ipazip_close(z);
			return ipazip_fail(z, "the archive's directory is broken");
		}
		if (e.name_len < 9 || memcmp(e.name, "Payload/", 8) != 0 || (slash = memchr(e.name + 8, '/', e.name_len - 8u)) == NULL) {
			continue;
		}
		len = (size_t)(slash - (e.name + 8));
		if (len < 5 || len > 255 || memcmp(slash - 4, ".app", 4) != 0) {
			continue;
		}
		if (e.name[8] == '.' || memchr(e.name + 8, 0, len) != NULL ||
		    (z->app[0] != 0 && (strlen(z->app) != len || memcmp(z->app, e.name + 8, len) != 0))) {
			ipazip_close(z);
			return ipazip_fail(z, "more than one application in it");
		}
		memcpy(z->app, e.name + 8, len);
	}
	if (z->app[0] == 0) {
		ipazip_close(z);
		return ipazip_fail(z, "not an iOS application: no Payload/*.app");
	}
	return 0;
}

/* the entry's path below the bundle, terminated, a directory's slash cut off; 0 it is not in the bundle, -1 a bad path */
static inline int
ipazip_path(struct ipazip *z, const struct ipazip_entry *e, char path[1024], bool *directory)
{
	size_t skip = 8 + strlen(z->app) + 1, len;

	if (e->name_len < skip || memcmp(e->name, "Payload/", 8) != 0 || memcmp(e->name + 8, z->app, skip - 9) != 0 || e->name[skip - 1] != '/') {
		return 0;
	}
	len = e->name_len - skip;
	*directory = len == 0 || e->name[e->name_len - 1] == '/' || (e->mode & S_IFMT) == S_IFDIR;
	if (len != 0 && e->name[e->name_len - 1] == '/') {
		len--;
	}
	if (len > 900 || memchr(e->name + skip, 0, len) != NULL) {
		return ipazip_fail(z, "a path in it is too long or broken");
	}
	memcpy(path, e->name + skip, len);
	path[len] = 0;
	int depth = 0;

	for (const char *p = path; len != 0;) {
		size_t n = strcspn(p, "/");

		if (++depth > IPAZIP_DEPTH) {
			return ipazip_fail(z, "a path in it is too deep");
		}

		if (n == 0 || (n == 1 && p[0] == '.') || (n == 2 && p[0] == '.' && p[1] == '.')) {
			return ipazip_fail(z, "a path in it leads out: %.100s", path);
		}
		if (p[n] == 0) {
			break;
		}
		p += n + 1;
	}
	return 1;
}

/* the directory of path under root, made where it is missing; *last: the last component. A link on the way fails it */
static inline int
ipazip_walk(struct ipazip *z, int root, char *path, char **last)
{
	int fd = dup(root);

	for (char *slash; fd >= 0 && (slash = strchr(path, '/')) != NULL; path = slash + 1) {
		int next;

		*slash = 0;
		if (mkdirat(fd, path, 0755) != 0 && errno != EEXIST) {
			next = -1;
		} else {
			next = openat(fd, path, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
		}
		close(fd);
		fd = next;
	}
	if (fd < 0) {
		(void)ipazip_fail(z, "a directory: %s: %s", path, strerror(errno));
	}
	*last = path;
	return fd;
}

/* the entry's bytes, unpacked and checked, to the file out (or, out < 0, to mem of e->bytes) */
static inline int
ipazip_data(struct ipazip *z, const struct ipazip_entry *e, int out, uint8_t *mem)
{
	uint8_t local[30], *in = NULL, *to = NULL;
	uint64_t at;
	uint32_t left = e->packed, made = 0;
	uLong crc = crc32(0, NULL, 0);
	z_stream s;
	bool stream = false, ended = false;
	int result = -1;

	memset(&s, 0, sizeof(s));
	if ((e->flags & 1) != 0 || (e->method != 0 && e->method != 8) || (e->method == 0 && e->packed != e->bytes)) {
		return ipazip_fail(z, "an entry is encrypted or packed in a way not supported");
	}
	if (ipazip_pread(z, e->at, local, sizeof(local)) != 0) {
		return -1;
	}
	at = (uint64_t)e->at + 30 + ipazip_le16(local + 26) + ipazip_le16(local + 28);   /* the local header's own lengths */
	if (ipazip_le32(local) != 0x04034b50u || at > z->size || left > z->size - at) {
		return ipazip_fail(z, "an entry lies outside the archive");
	}
	in = malloc(IPAZIP_BUF);
	to = malloc(IPAZIP_BUF);
	if (in == NULL || to == NULL || (e->method == 8 && inflateInit2(&s, -MAX_WBITS) != Z_OK)) {
		(void)ipazip_fail(z, "no memory");
		goto out;
	}
	stream = e->method == 8;
	while (!ended) {
		uint32_t got;
		const uint8_t *from = to;

		if (s.avail_in == 0 && left != 0) {
			uint32_t n = left < IPAZIP_BUF ? left : IPAZIP_BUF;

			if (ipazip_pread(z, at, in, n) != 0) {
				goto out;
			}
			at += n;
			left -= n;
			s.next_in = in;
			s.avail_in = n;
		}
		if (stream) {
			int r;

			s.next_out = to;
			s.avail_out = IPAZIP_BUF;
			r = inflate(&s, Z_NO_FLUSH);
			got = IPAZIP_BUF - s.avail_out;
			ended = r == Z_STREAM_END;
			if (!ended && (r != Z_OK || (got == 0 && s.avail_in == 0 && left == 0))) {
				(void)ipazip_fail(z, "an entry's packed data is broken");
				goto out;
			}
		} else {
			from = in;
			got = s.avail_in;
			s.avail_in = 0;
			ended = left == 0;
		}
		if (got > e->bytes - made) {
			(void)ipazip_fail(z, "an entry is larger than it says");
			goto out;
		}
		crc = crc32(crc, from, got);
		if (out < 0) {
			memcpy(mem + made, from, got);
		}
		for (uint32_t put = 0; out >= 0 && put < got;) {
			ssize_t n = write(out, from + put, got - put);

			if (n <= 0) {
				(void)ipazip_fail(z, "writing: %s", strerror(errno));
				goto out;
			}
			put += (uint32_t)n;
		}
		made += got;
	}
	if (made != e->bytes || (uint32_t)crc != e->crc) {
		(void)ipazip_fail(z, "an entry is damaged (its checksum differs)");
		goto out;
	}
	result = 0;
out:
	if (stream) {
		inflateEnd(&s);
	}
	free(in);
	free(to);
	return result;
}

/*
 * Does the target of a link at path stay in the bundle, whatever it goes through on the way? Its ".." may only come first: there
 * they climb the directories the link itself lies in, which are real ones. Behind a name, ".." would leave from wherever that
 * name leads when it is a link too ("d/up/..", with d/up -> "..", is outside), so that is refused.
 */
static inline bool
ipazip_link_ok(const char *path, const char *target)
{
	int depth = 0;
	bool named = false;

	if (target[0] == '/' || target[0] == 0) {
		return false;
	}
	for (const char *p = path; (p = strchr(p, '/')) != NULL; p++) {
		depth++;
	}
	for (const char *p = target;;) {
		size_t n = strcspn(p, "/");

		if (n == 2 && p[0] == '.' && p[1] == '.') {
			if (named || --depth < 0) {
				return false;
			}
		} else if (n != 0 && !(n == 1 && p[0] == '.')) {
			named = true;
		}
		if (p[n] == 0) {
			return true;
		}
		p += n + 1;
	}
}

/* the bundle into NAME.app in the open directory top. What was unpacked before a failure stays: the caller removes it */
static inline int
ipazip_unpack(struct ipazip *z, int top)
{
	int root = -1, result = -1;

	if ((mkdirat(top, z->app, 0755) != 0) || (root = openat(top, z->app, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC)) < 0) {
		(void)ipazip_fail(z, "%s: %s", z->app, strerror(errno));
		goto out;
	}
	for (int links = 0; links < 2; links++) {               /* the links after everything else */
		uint32_t at = 0;

		for (uint32_t n = 0; n < z->entries; n++) {
			struct ipazip_entry e;
			char path[1024], shown[1024], *last;
			bool directory, link;
			int r, dir, fd;

			if (!ipazip_next(z, &at, &e) || (r = ipazip_path(z, &e, path, &directory)) < 0) {
				goto out;
			}
			link = (e.mode & S_IFMT) == S_IFLNK;
			if (r == 0 || path[0] == 0 || link != (links == 1)) {
				continue;
			}
			if ((e.mode & S_IFMT) != 0 && !link && !directory && !S_ISREG(e.mode)) {
				(void)ipazip_fail(z, "an entry that is no file");
				goto out;
			}
			memcpy(shown, path, sizeof(shown));
			if ((dir = ipazip_walk(z, root, path, &last)) < 0) {
				goto out;
			}
			r = 0;
			if (link) {
				char target[1024] = "";

				if (e.bytes == 0 || e.bytes >= sizeof(target)) {
					r = ipazip_fail(z, "a link's target is too long");
				} else if ((r = ipazip_data(z, &e, -1, (uint8_t *)target)) == 0) {
					if (strlen(target) != e.bytes || !ipazip_link_ok(shown, target)) {
						r = ipazip_fail(z, "a link leads out: %.100s", shown);
					} else if (symlinkat(target, dir, last) != 0) {
						r = ipazip_fail(z, "%.100s: %s", shown, strerror(errno));
					}
				}
			} else if (directory) {
				if (mkdirat(dir, last, 0755) != 0 && errno != EEXIST) {
					r = ipazip_fail(z, "%.100s: %s", shown, strerror(errno));
				}
			} else if ((fd = openat(dir, last, O_CREAT | O_EXCL | O_WRONLY | O_NOFOLLOW | O_CLOEXEC, 0644)) < 0) {
				r = ipazip_fail(z, "%.100s: %s", shown, strerror(errno));
			} else {
				r = ipazip_data(z, &e, fd, NULL);
				/* (no modes in it, from Windows: which files are programs is not known, so all may be) */
				if (r == 0 && fchmod(fd, e.mode == 0 ? 0755 : (e.mode & 0755) | 0644) != 0) {
					r = ipazip_fail(z, "%.100s: %s", shown, strerror(errno));
				}
				if (close(fd) != 0 && r == 0) {
					r = ipazip_fail(z, "%.100s: %s", shown, strerror(errno));
				}
			}
			close(dir);
			if (r != 0) {
				goto out;
			}
		}
	}
	result = 0;
out:
	if (root >= 0) {
		close(root);
	}
	return result;
}

/* bytes the bundle takes unpacked */
static inline uint64_t
ipazip_total(const struct ipazip *z)
{
	struct ipazip_entry e;
	uint64_t total = 0;
	uint32_t at = 0;

	for (uint32_t n = 0; n < z->entries && ipazip_next(z, &at, &e); n++) {
		total += e.bytes;
	}
	return total;
}

#endif /* _IPAZIP_H_ */
