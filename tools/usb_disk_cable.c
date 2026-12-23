/* SPDX-License-Identifier: MIT-0 */
/*
 * usb_disk_cable.c: a stand-in for the few functions of libusb that tools/usb-disk.py calls, with a phone at the other end: the
 * kernel's own asking side (hakios.usb_disk.h) in a thread. So the server's loop runs as it is, without a cable: a phone that is not
 * there yet, an interface another program still has, questions that get lost, an answer the phone takes only half of, a phone that asks
 * nothing for a while, and the cable pulled and put back. It ends the program: 0 when every byte the phone read was right.
 *
 * What it cannot show: a controller, packets, a computer's USB stack. That needs the phone.
 */
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>
#include <zlib.h>
#define crc32(seed, buf, len) ((uint32_t)crc32(seed, (const Bytef *)(buf), (uInt)(len)))
#include "hakios.usb_disk.h"

#define CHECK(c, ...) do { if (!(c)) { printf("usb-disk-cable: FAIL: " __VA_ARGS__); printf("\n"); fflush(stdout); _exit(1); } } while (0)
#define GONE    (-4)    /* LIBUSB_ERROR_NO_DEVICE */
#define LATE    (-7)    /* LIBUSB_ERROR_TIMEOUT */
#define BUSY    (-6)

static pthread_mutex_t mtx = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t moved = PTHREAD_COND_INITIALIZER;
static uint8_t question[USBD_HEAD], answer_at[USBD_HEAD + USBD_MOST];
static bool asked, answered, pulled, started;
static uint32_t room;
static int answer_len, opens, claims, exchanges, pulls, slow;
static uint8_t *disk;
static long size;

/* false: the time went by */
static bool
wait_for(const bool *what, int ms)
{
	struct timespec t;

	clock_gettime(CLOCK_REALTIME, &t);
	t.tv_nsec += (long)(ms % 1000) * 1000000;
	t.tv_sec += ms / 1000 + t.tv_nsec / 1000000000;
	t.tv_nsec %= 1000000000;
	while (!*what && !(what == &asked && pulled)) {
		if (ms == 0) {
			pthread_cond_wait(&moved, &mtx);
		} else if (pthread_cond_timedwait(&moved, &mtx, &t) == ETIMEDOUT) {
			return *what;
		}
	}
	return *what;
}

/* the phone's half of the cable */
static int
exchange(void *ctx, const uint8_t ask[USBD_HEAD], uint32_t most, const uint8_t **answer)
{
	int n = 0;

	(void)ctx;
	pthread_mutex_lock(&mtx);
	exchanges++;
	room = (most + 511) / 512 * 512;
	if (exchanges % 50 == 0) {              /* pulled, and back a little later */
		pulled = true;
		pulls++;
		asked = answered = false;
	} else if (exchanges % 23 == 0) {       /* the question never arrives */
		asked = answered = false;
	} else {
		memcpy(question, ask, USBD_HEAD);
		answered = false;
		asked = true;
	}
	pthread_cond_broadcast(&moved);
	if (wait_for(&answered, 100)) {
		n = answer_len;
		CHECK(n <= (int)most, "%d bytes of answer where the phone has room for %u", n, most);
		*answer = answer_at;
	}
	asked = answered = false;
	pthread_mutex_unlock(&mtx);
	return n;
}

static void *
phone(void *arg)
{
	struct usbd_client c = { .exchange = exchange };
	static uint8_t buf[400000];

	(void)arg;
	CHECK(usbd_hello(&c) == 0 && c.size == (uint64_t)size, "hello");
	for (int i = 0; i < 300; i++) {
		uint64_t at = (uint64_t)rand() % (uint64_t)size, len = (uint64_t)rand() % sizeof(buf);

		len = len > (uint64_t)size - at ? (uint64_t)size - at : len;
		CHECK(usbd_read(&c, at, buf, len) == 0 && memcmp(buf, disk + at, len) == 0, "a read of %llu at %llu", (unsigned long long)len, (unsigned long long)at);
		if (i == 100) {
			sleep(2);               /* asks nothing: no read may be given up for that */
		}
	}
	CHECK(pulls >= 5 && slow >= 5 && opens >= pulls && c.again > 20, "the trouble was not there (%d pulls, %d slow, %d opens)", pulls, slow, opens);
	printf("usb-disk-cable: PASS (%d questions, %d times pulled, %d slow answers)\n", exchanges, pulls, slow);
	fflush(stdout);
	_exit(0);
}

int
libusb_init(void **ctx)
{
	FILE *f = fopen(getenv("IMAGE"), "rb");

	(void)ctx;
	CHECK(f != NULL && fseek(f, 0, SEEK_END) == 0 && (size = ftell(f)) > 0 && fseek(f, 0, SEEK_SET) == 0, "the image");
	disk = malloc((size_t)size);
	CHECK(disk != NULL && fread(disk, 1, (size_t)size, f) == (size_t)size, "the image");
	fclose(f);
	srand(5);
	return 0;
}

void *
libusb_open_device_with_vid_pid(void *ctx, uint16_t vid, uint16_t pid)
{
	(void)ctx;
	CHECK(vid == 0x1209 && pid == 2, "another device looked for");
	return opens++ < 2 ? NULL : &opens;     /* not there yet */
}

int
libusb_claim_interface(void *dev, int which)
{
	pthread_t t;

	CHECK(dev != NULL && which == 2, "interface %d claimed: the disk's is 2", which);
	if (claims++ == 0) {
		return BUSY;
	}
	pthread_mutex_lock(&mtx);
	pulled = false;
	pthread_mutex_unlock(&mtx);
	if (!started) {
		started = true;
		CHECK(pthread_create(&t, NULL, phone, NULL) == 0, "a thread");
	}
	return 0;
}

int
libusb_bulk_transfer(void *dev, unsigned char ep, unsigned char *data, int len, int *got, unsigned int ms)
{
	int e = 0;

	CHECK(dev != NULL && (ep == 0x83 || ep == 0x03), "endpoint %#x", ep);
	pthread_mutex_lock(&mtx);
	*got = 0;
	if (ep == 0x83) {
		CHECK(len >= 512, "room for %d bytes: less than a packet is an overflow", len);
		if (wait_for(&asked, (int)ms)) {
			memcpy(data, question, USBD_HEAD);
			*got = USBD_HEAD;
			asked = false;
		} else {
			e = pulled ? GONE : LATE;
			CHECK(e == GONE, "a read given up although the phone is there");
		}
	} else if (pulled) {
		e = GONE;
	} else if (rand() % 20 == 0) {          /* the phone took half of it and no more */
		slow++;
		*got = len / 2;
		e = LATE;
	} else {
		/* the phone's transfer ends with a short packet or when its room, whole packets, is full */
		CHECK(len <= (int)sizeof(answer_at) && (len % 512 != 0 || len == (int)room), "%d bytes: the phone waits on", len);
		memcpy(answer_at, data, (size_t)len);
		answer_len = *got = len;
		answered = true;
		pthread_cond_broadcast(&moved);
	}
	pthread_mutex_unlock(&mtx);
	return e;
}

int
libusb_release_interface(void *dev, int which)
{
	return dev != NULL && which == 2 ? 0 : -1;
}

void
libusb_close(void *dev)
{
	CHECK(dev != NULL, "nothing closed");
}
