/* SPDX-License-Identifier: MIT-0 */
/*
 * A disk that is on a computer at the other end of the USB cable, read only: what the two say to each other, as plain C. The kernel's
 * side is hakios.usb_disk.c, the computer's tools/usb-disk.py, the tests tools/usb-disk-test.sh.
 *
 * The phone asks and the computer answers, one question at a time. Both send a header of 64 bytes, little endian:
 *   0 magic   4 number   8 question: what (HELLO, READ); answer: 0 or an error   12 bytes of data   16 question: where; answer: the
 *   image's size   24 the image's identity (0 in the first HELLO)   32 the data's CRC-32   36 zeros   60 the CRC-32 of the 60 before it
 * The answer's data follows its header in the same transfer. There is no question that writes.
 *
 * An answer that is late, broken or to another question is thrown away and the question asked again under the same number: reading twice
 * does no harm. The image's identity goes with every question and every answer, so that another image served after the cable was pulled
 * is an error and never a disk half of one and half of the other.
 */
#ifndef _HAKIOS_USB_DISK_H_
#define _HAKIOS_USB_DISK_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define USBD_ASK                0x31716453u     /* "Sdq1" */
#define USBD_ANSWER             0x31616453u     /* "Sda1" */
#define USBD_HEAD               64u
#define USBD_MOST               (128u * 1024u)  /* bytes of one read */

enum { USBD_HELLO = 1, USBD_READ = 2 };
enum { USBD_OK = 0, USBD_E_ASK = 1, USBD_E_RANGE = 2, USBD_E_IMAGE = 3, USBD_E_FILE = 4 };

struct usbd_head {
	uint32_t        magic, number, what, bytes;
	uint64_t        where, image;
	uint32_t        data_crc;
};

static inline void
usbd_put(uint8_t *b, uint64_t v, int n)
{
	for (int i = 0; i < n; i++) {
		b[i] = (uint8_t)(v >> (8 * i));
	}
}

static inline uint64_t
usbd_get(const uint8_t *b, int n)
{
	uint64_t v = 0;

	for (int i = n - 1; i >= 0; i--) {
		v = v << 8 | b[i];
	}
	return v;
}

/* (crc32(seed, buf, len): the IEEE CRC-32 libkern has) */
static inline void
usbd_pack(const struct usbd_head *h, uint8_t b[USBD_HEAD])
{
	memset(b, 0, USBD_HEAD);
	usbd_put(b, h->magic, 4);
	usbd_put(b + 4, h->number, 4);
	usbd_put(b + 8, h->what, 4);
	usbd_put(b + 12, h->bytes, 4);
	usbd_put(b + 16, h->where, 8);
	usbd_put(b + 24, h->image, 8);
	usbd_put(b + 32, h->data_crc, 4);
	usbd_put(b + 60, crc32(0, b, 60), 4);
}

/* false: not a header of this kind */
static inline bool
usbd_unpack(struct usbd_head *h, const uint8_t b[USBD_HEAD], uint32_t magic)
{
	h->magic = (uint32_t)usbd_get(b, 4);
	h->number = (uint32_t)usbd_get(b + 4, 4);
	h->what = (uint32_t)usbd_get(b + 8, 4);
	h->bytes = (uint32_t)usbd_get(b + 12, 4);
	h->where = usbd_get(b + 16, 8);
	h->image = usbd_get(b + 24, 8);
	h->data_crc = (uint32_t)usbd_get(b + 32, 4);
	return h->magic == magic && (uint32_t)usbd_get(b + 60, 4) == crc32(0, b, 60);
}

/* ---- the side that asks ---- */

struct usbd_client {
	uint64_t        size, image;            /* from the first HELLO; 0 before it */
	uint32_t        number;
	uint64_t        again, thrown;          /* questions asked again; answers thrown away */
	/*
	 * The question sent, and what comes back put at *answer (it stays the transport's, until the next call): how many bytes, 0 when
	 * nothing came in the time a try has, less than 0 when it is of no use to go on (the wait was given up).
	 */
	int             (*exchange)(void *ctx, const uint8_t ask[USBD_HEAD], uint32_t most, const uint8_t **answer);
	void            *ctx;
};

/* one question until it has its answer: 0, -1 given up, -2 the computer refuses it, -3 another image */
static inline int
usbd_ask(struct usbd_client *c, uint32_t what, uint64_t where, uint8_t *to, uint32_t bytes, struct usbd_head *a)
{
	struct usbd_head q = { .magic = USBD_ASK, .number = ++c->number, .what = what, .bytes = bytes, .where = where, .image = c->image };
	uint8_t ask[USBD_HEAD];

	usbd_pack(&q, ask);
	for (;; c->again++) {
		const uint8_t *b = NULL;
		int n = c->exchange(c->ctx, ask, USBD_HEAD + bytes, &b);

		if (n < 0) {
			return -1;
		}
		if (n == 0) {
			continue;
		}
		if (n < (int)USBD_HEAD || !usbd_unpack(a, b, USBD_ANSWER) || a->number != q.number ||
		    (a->what == USBD_OK && (a->bytes != bytes || (uint32_t)n != USBD_HEAD + bytes))) {
			c->thrown++;
			continue;
		}
		if (a->what == USBD_E_IMAGE || (a->what == USBD_OK && c->image != 0 && a->image != c->image)) {
			return -3;
		}
		if (a->what != USBD_OK) {
			return -2;
		}
		if (bytes != 0) {
			/* copied first and checked where it is now: the buffer it came in is the controller's */
			memcpy(to, b + USBD_HEAD, bytes);
			if (crc32(0, to, bytes) != a->data_crc) {
				c->thrown++;
				continue;
			}
		}
		return 0;
	}
}

static inline int
usbd_hello(struct usbd_client *c)
{
	struct usbd_head a;
	int e = usbd_ask(c, USBD_HELLO, 0, NULL, 0, &a);

	if (e == 0 && (a.image == 0 || a.where == 0)) {
		return -2;
	}
	if (e == 0) {
		c->image = a.image;
		c->size = a.where;
	}
	return e;
}

static inline int
usbd_read(struct usbd_client *c, uint64_t where, uint8_t *to, uint64_t len)
{
	if (c->image == 0 || where > c->size || len > c->size - where) {
		return -2;
	}
	while (len != 0) {
		uint32_t n = len < USBD_MOST ? (uint32_t)len : USBD_MOST;
		struct usbd_head a;
		int e = usbd_ask(c, USBD_READ, where, to, n, &a);

		if (e != 0) {
			return e;
		}
		where += n;
		to += n;
		len -= n;
	}
	return 0;
}

/* ---- the side that answers (the computer's is written in Python; this one is for a kernel that asks itself, and for the tests) ---- */

/* the answer to a question put into out (USBD_HEAD + USBD_MOST bytes): its length, 0 for something that is no question */
static inline uint32_t
usbd_answer(uint64_t size, uint64_t image, int (*read)(uint64_t, uint8_t *, uint64_t), const uint8_t ask[USBD_HEAD], uint8_t *out)
{
	struct usbd_head q, a;

	if (!usbd_unpack(&q, ask, USBD_ASK)) {
		return 0;
	}
	a = (struct usbd_head){ .magic = USBD_ANSWER, .number = q.number, .what = USBD_OK, .where = size, .image = image };
	if (q.image != 0 && q.image != image) {
		a.what = USBD_E_IMAGE;
	} else if (q.what == USBD_READ) {
		if (q.bytes == 0 || q.bytes > USBD_MOST || q.where > size || q.bytes > size - q.where) {
			a.what = USBD_E_RANGE;
		} else if (read(q.where, out + USBD_HEAD, q.bytes) != 0) {
			a.what = USBD_E_FILE;
		} else {
			a.bytes = q.bytes;
			a.data_crc = crc32(0, out + USBD_HEAD, q.bytes);
		}
	} else if (q.what != USBD_HELLO || q.bytes != 0) {
		a.what = USBD_E_ASK;
	}
	usbd_pack(&a, out);
	return USBD_HEAD + a.bytes;
}

#endif /* _HAKIOS_USB_DISK_H_ */
