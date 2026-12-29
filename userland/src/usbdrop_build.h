/* SPDX-License-Identifier: MIT-0 */
/*
 * usbdrop_build.h: the folder onto the volume, share_build(): the half of usbdrop_share.h (which includes it, behind what both
 * halves use) that writes FAT32. The volume has just been formatted (usbmsc_fat32_format()) and no computer sees it yet.
 */
#ifndef _USBDROP_BUILD_H_
#define _USBDROP_BUILD_H_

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
share_put_file(struct share *s, int in, const char *name, uint64_t size, uint32_t *cluster, uint32_t *got, uint64_t *hash)
{
	uint32_t n = (uint32_t)((size + s->v.cluster_bytes - 1) / s->v.cluster_bytes);
	int fd = openat(in, name, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
	struct stat st;
	uint64_t done = 0;

	*cluster = 0;
	*got = 0;
	*hash = SHARE_HASH0;
	if (fd < 0 || fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || (n != 0 && (*cluster = share_alloc(s, n)) == 0)) {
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
share_put_dir(struct share *s, int in, const char *name_in, const char *path, const char *host, uint32_t cluster, uint32_t parent, int depth)
{
	char sub_path[PATH_MAX], sub_host[PATH_MAX];
	struct share_dir d = { 0 };
	struct dirent *de;
	DIR *dir;
	int fd = openat(in, name_in, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC), result = -1;
	uint8_t *e;

	if (fd < 0 || (dir = fdopendir(fd)) == NULL) {
		if (fd >= 0) {
			close(fd);
		}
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
		    fstatat(fd, de->d_name, &st, AT_SYMLINK_NOFOLLOW) != 0 ||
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
			    share_put_dir(s, fd, de->d_name, sub_path, sub_host, c, depth == 0 ? 0 : cluster, depth + 1) != 0) {
				goto out;
			}
		} else {
			uint32_t c, got;
			uint64_t hash;

			if ((uint64_t)st.st_size > s->budget || st.st_size > 0xffffffffll ||
			    share_put_file(s, fd, de->d_name, (uint64_t)st.st_size, &c, &got, &hash) != 0) {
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
	if (share_open_root(s) != 0) {
		return -1;
	}
	if ((s->fat = calloc(1, (size_t)fat_bytes)) == NULL) {
		close(s->root);
		return -1;
	}
	s->fat[0] = 0x0ffffff8u;
	s->fat[1] = s->fat[2] = 0x0fffffffu;
	if (share_put_dir(s, s->root, ".", "", "", 2, 0, 0) == 0 && s->read(s->ctx, 512, info, sizeof(info)) == 0) {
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
	close(s->root);
	return result;
}

#endif /* _USBDROP_BUILD_H_ */
