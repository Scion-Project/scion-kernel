/* SPDX-License-Identifier: MIT-0 */
/*
 * fatdrop.h: the files and directories of a FAT32 volume, read through a callback. For the installer of what a
 * computer drops onto the phone's USB volume (usbdropd.c); tools/fatdrop_test.c checks it on the build machine. It never
 * writes. The volume is a computer's work, so nothing in it is trusted: every number is checked, every walk is bounded.
 * The layout: Microsoft's FAT specification (fatgen103).
 */
#ifndef _FATDROP_H_
#define _FATDROP_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

typedef int (*fatdrop_read_fn)(void *ctx, uint64_t offset, void *to, size_t len);       /* 0: read */

struct fatdrop {
	fatdrop_read_fn read;
	void            *ctx;
	uint32_t        cluster_bytes, root_cluster, cluster_count;
	uint64_t        fat_at, data_at;        /* byte offsets: the first FAT, cluster 2 */
};

struct fatdrop_file {
	char            name[768];              /* UTF-8 */
	uint32_t        first_cluster, size;
	uint8_t         attr;                   /* 0x02 hidden, 0x04 system, 0x10 a directory */
};

static inline uint32_t
fatdrop_le16(const uint8_t *p)
{
	return (uint32_t)p[0] | (uint32_t)p[1] << 8;
}

static inline uint32_t
fatdrop_le32(const uint8_t *p)
{
	return fatdrop_le16(p) | fatdrop_le16(p + 2) << 16;
}

static inline int
fatdrop_open(struct fatdrop *v, fatdrop_read_fn read, void *ctx, uint64_t volume_bytes)
{
	uint8_t b[512];
	uint64_t total, reserved, nfats, fat, spc, meta, clusters;

	memset(v, 0, sizeof(*v));
	v->read = read;
	v->ctx = ctx;
	if (volume_bytes < sizeof(b) || read(ctx, 0, b, sizeof(b)) != 0) {
		return -1;
	}
	spc = b[13];
	reserved = fatdrop_le16(b + 14);
	nfats = b[16];
	total = fatdrop_le32(b + 32);
	fat = fatdrop_le32(b + 36);
	v->root_cluster = fatdrop_le32(b + 44);
	if (b[510] != 0x55 || b[511] != 0xaa || fatdrop_le16(b + 11) != 512 || spc == 0 || spc > 128 || (spc & (spc - 1)) != 0 ||
	    reserved == 0 || nfats == 0 || nfats > 2 || fatdrop_le16(b + 17) != 0 || fatdrop_le16(b + 22) != 0 || fat == 0 ||
	    total > volume_bytes / 512) {
		return -1;
	}
	meta = reserved + nfats * fat;
	if (total <= meta) {
		return -1;
	}
	clusters = (total - meta) / spc;
	if (clusters > fat * 128 - 2) {
		clusters = fat * 128 - 2;       /* no more than the FAT has entries for */
	}
	if (clusters > 0x0ffffff0u) {
		return -1;
	}
	v->cluster_count = (uint32_t)clusters;
	v->cluster_bytes = (uint32_t)spc * 512;
	v->fat_at = reserved * 512;
	v->data_at = meta * 512;
	return v->root_cluster >= 2 && v->root_cluster - 2 < v->cluster_count ? 0 : -1;
}

/* 1: *next is the chain's next cluster; 0: the chain ends; -1: it is broken */
static inline int
fatdrop_next_cluster(struct fatdrop *v, uint32_t cluster, uint32_t *next)
{
	uint8_t e[4];
	uint32_t n;

	if (cluster < 2 || cluster - 2 >= v->cluster_count || v->read(v->ctx, v->fat_at + (uint64_t)cluster * 4, e, 4) != 0) {
		return -1;
	}
	n = fatdrop_le32(e) & 0x0fffffffu;
	if (n >= 0x0ffffff8u) {
		return 0;
	}
	if (n < 2 || n - 2 >= v->cluster_count) {
		return -1;
	}
	*next = n;
	return 1;
}

static inline uint8_t
fatdrop_sum(const uint8_t name[11])
{
	uint8_t sum = 0;

	for (int i = 0; i < 11; i++) {
		sum = (uint8_t)(((sum & 1) << 7) + (sum >> 1) + name[i]);
	}
	return sum;
}

static inline void
fatdrop_utf8(const uint16_t *u, size_t n, char *out, size_t cap)
{
	size_t at = 0;

	for (size_t i = 0; i < n && u[i] != 0 && at + 5 <= cap; i++) {
		uint32_t c = u[i];

		if (c >= 0xd800 && c < 0xdc00 && i + 1 < n && u[i + 1] >= 0xdc00 && u[i + 1] < 0xe000) {
			c = 0x10000 + ((c - 0xd800) << 10) + (u[++i] - 0xdc00u);
		} else if (c >= 0xd800 && c < 0xe000) {
			c = '?';                        /* half a pair */
		}
		if (c < 0x80) {
			out[at++] = (char)c;
		} else if (c < 0x800) {
			out[at++] = (char)(0xc0 | c >> 6);
			out[at++] = (char)(0x80 | (c & 0x3f));
		} else if (c < 0x10000) {
			out[at++] = (char)(0xe0 | c >> 12);
			out[at++] = (char)(0x80 | (c >> 6 & 0x3f));
			out[at++] = (char)(0x80 | (c & 0x3f));
		} else {
			out[at++] = (char)(0xf0 | c >> 18);
			out[at++] = (char)(0x80 | (c >> 12 & 0x3f));
			out[at++] = (char)(0x80 | (c >> 6 & 0x3f));
			out[at++] = (char)(0x80 | (c & 0x3f));
		}
	}
	out[at] = 0;
}

static inline void
fatdrop_short_name(const uint8_t *e, char *out)
{
	size_t at = 0, base = 8, ext = 3;

	while (base > 0 && e[base - 1] == ' ') {
		base--;
	}
	while (ext > 0 && e[8 + ext - 1] == ' ') {
		ext--;
	}
	for (size_t i = 0; i < base + ext; i++) {
		uint8_t c = i < base ? e[i] : e[8 + i - base];
		bool lower = (e[12] & (i < base ? 0x08 : 0x10)) != 0;

		if (i == base) {
			out[at++] = '.';
		}
		/* the code page is not known: anything past ASCII is a question mark */
		out[at++] = c >= 'A' && c <= 'Z' && lower ? (char)(c + 32) : c < 0x20 || c > 0x7e ? '?' : (char)c;
	}
	out[at] = 0;
}

/* everything in the directory at cluster (0: the root) but its dot entries to each(); what it returns, if not 0, ends the walk. -1: the directory is broken */
static inline int
fatdrop_list(struct fatdrop *v, uint32_t cluster, int (*each)(void *ctx, const struct fatdrop_file *f), void *each_ctx)
{
	static const uint8_t at[13] = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 };
	uint16_t name[260];
	uint8_t sector[512], sum = 0;
	int due = 0, units = 0;         /* due: the long name's next piece; 0 with units set: all are here */

	if (cluster == 0) {
		cluster = v->root_cluster;
	}
	if (cluster < 2 || cluster - 2 >= v->cluster_count) {
		return -1;
	}
	for (int walked = 0; walked < 1024; walked++) {
		for (uint32_t off = 0; off < v->cluster_bytes; off += sizeof(sector)) {
			if (v->read(v->ctx, v->data_at + (uint64_t)(cluster - 2) * v->cluster_bytes + off, sector, sizeof(sector)) != 0) {
				return -1;
			}
			for (const uint8_t *e = sector; e < sector + sizeof(sector); e += 32) {
				struct fatdrop_file f;
				int r;

				if (e[0] == 0) {
					return 0;
				}
				if (e[0] == 0xe5) {
					units = 0;
					continue;
				}
				if ((e[11] & 0x3f) == 0x0f) {
					int n = e[0] & 0x1f;

					if (e[0] & 0x40) {
						units = n >= 1 && n <= 20 ? n * 13 : 0;
						due = n;
						sum = e[13];
					}
					if (units == 0 || n != due || n == 0 || e[13] != sum) {
						units = 0;
						continue;
					}
					for (int i = 0; i < 13; i++) {
						name[(n - 1) * 13 + i] = (uint16_t)fatdrop_le16(e + at[i]);
					}
					due--;
					continue;
				}
				if ((e[11] & 0x08) == 0 && e[0] != '.') {
					memset(&f, 0, sizeof(f));
					if (units != 0 && due == 0 && fatdrop_sum(e) == sum) {
						fatdrop_utf8(name, (size_t)units, f.name, sizeof(f.name));
					} else {
						fatdrop_short_name(e, f.name);
					}
					f.first_cluster = fatdrop_le16(e + 20) << 16 | fatdrop_le16(e + 26);
					f.size = fatdrop_le32(e + 28);
					f.attr = e[11];
					r = each(each_ctx, &f);
					if (r != 0) {
						return r;
					}
				}
				units = 0;
			}
		}
		int r = fatdrop_next_cluster(v, cluster, &cluster);

		if (r <= 0) {
			return r;
		}
	}
	return -1;
}

/* the file's bytes to sink(), in order; buf holds at least a cluster. -1: the chain does not hold the file */
static inline int
fatdrop_extract(struct fatdrop *v, const struct fatdrop_file *f, int (*sink)(void *ctx, const void *data, size_t len), void *sink_ctx,
    void *buf, size_t buf_len)
{
	uint64_t left = f->size;
	uint32_t cluster = f->first_cluster;

	if (left != 0 && buf_len < v->cluster_bytes) {
		return -1;
	}
	while (left != 0) {
		uint32_t first = cluster, next = 0;
		uint64_t run = v->cluster_bytes, n;
		int r = 0;

		if (cluster < 2 || cluster - 2 >= v->cluster_count) {
			return -1;
		}
		/* clusters that lie one after another are read at once */
		while (run < left) {
			r = fatdrop_next_cluster(v, cluster, &next);
			if (r <= 0) {
				return -1;              /* the chain ends before the file does */
			}
			if (next != cluster + 1 || run + v->cluster_bytes > buf_len) {
				break;
			}
			cluster = next;
			run += v->cluster_bytes;
		}
		n = run < left ? run : left;
		if (v->read(v->ctx, v->data_at + (uint64_t)(first - 2) * v->cluster_bytes, buf, (size_t)n) != 0) {
			return -1;
		}
		r = sink(sink_ctx, buf, (size_t)n);
		if (r != 0) {
			return r;
		}
		left -= n;
		cluster = next;
	}
	return 0;
}

#endif /* _FATDROP_H_ */
