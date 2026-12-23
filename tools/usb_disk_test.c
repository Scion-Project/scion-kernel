/* SPDX-License-Identifier: MIT-0 */
/*
 * usb_disk_test.c: the protocol of the disk on the USB cable (hakios.usb_disk.h) with everything that goes wrong on a cable: answers
 * lost, late, cut and broken, another image after a replug. With a file descriptor pair, the same questions to tools/usb-disk.py.
 */
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <zlib.h>
#define crc32(seed, buf, len) ((uint32_t)crc32(seed, (const Bytef *)(buf), (uInt)(len)))
#include "hakios.usb_disk.h"

#define CHECK(c, ...) do { if (!(c)) { printf("usb-disk-test: FAIL: " __VA_ARGS__); printf("\n"); exit(1); } } while (0)
#define SIZE    (1024u * 1024u + 4096u)

static uint8_t disk[SIZE], buf[SIZE], out[USBD_HEAD + USBD_MOST], late[USBD_HEAD + USBD_MOST];
static uint32_t late_len;
static uint64_t image = 0x1122334455667788;
static int trouble, given_up, bad_file, tries;
static int in_fd = -1, out_fd = -1;

static int
file_read(uint64_t at, uint8_t *to, uint64_t len)
{
	CHECK(at <= SIZE && len <= SIZE - at && len <= USBD_MOST, "the answering side read outside the image");
	memcpy(to, disk + at, len);
	return bad_file;
}

static int
exchange(void *ctx, const uint8_t ask[USBD_HEAD], uint32_t most, const uint8_t **answer)
{
	uint32_t n;

	(void)ctx;
	tries++;
	if (given_up && tries > 5) {
		return -1;
	}
	if (in_fd >= 0) {
		CHECK(write(out_fd, ask, USBD_HEAD) == USBD_HEAD, "a question to the server");
		for (n = 0; n < most;) {
			ssize_t r = read(in_fd, out + n, (n < USBD_HEAD ? USBD_HEAD : most) - n);
			CHECK(r > 0, "the server is gone");
			n += (uint32_t)r;
			if (n == USBD_HEAD && usbd_get(out + 8, 4) != USBD_OK) {
				break;
			}
		}
		*answer = out;
		return (int)n;
	}
	n = usbd_answer(SIZE, image, file_read, ask, out);
	CHECK(n != 0 && n <= most, "%u bytes of answer where %u are waited for", n, most);
	*answer = out;
	if (given_up) {
		return 0;
	}
	switch (trouble ? rand() % 12 : 11) {
	case 0: return 0;                                       /* lost */
	case 1: out[rand() % 60] ^= 1 << rand() % 8; return (int)n;
	case 2: if (n > USBD_HEAD) { out[USBD_HEAD + (uint32_t)rand() % (n - USBD_HEAD)] ^= 0x40; } return (int)n;
	case 3: out[n - 1] ^= 0x55; return (int)(n - 1);        /* cut: what is after it is not the answer's */
	case 4: return rand() % (int)USBD_HEAD + 1;
	case 5:                                                 /* the answer before it, once more */
		if (late_len != 0) {
			*answer = late;
			return (int)late_len;
		}
		return 0;
	default:
		memcpy(late, out, n);
		late_len = n;
		return (int)n;
	}
}

static void
reads(struct usbd_client *c, int count)
{
	for (int i = 0; i < count; i++) {
		uint64_t at = (uint64_t)rand() % (SIZE + 1), len = (uint64_t)rand() % (rand() % 5 ? 40000 : 400000);

		len = len > SIZE - at ? SIZE - at : len;
		memset(buf, 0xcc, sizeof(buf));
		CHECK(usbd_read(c, at, buf, len) == 0, "a read of %llu at %llu", (unsigned long long)len, (unsigned long long)at);
		CHECK(memcmp(buf, disk + at, len) == 0, "a read gave other bytes");
		CHECK(len == SIZE || buf[len] == 0xcc, "a read wrote past its end");
	}
}

int
main(int argc, char **argv)
{
	struct usbd_client c = { .exchange = exchange };

	srand(11);
	for (uint32_t i = 0; i < SIZE; i++) {
		disk[i] = (uint8_t)(rand() >> 9);
	}
	if (argc == 2) {                /* write the image */
		FILE *f = fopen(argv[1], "wb");
		CHECK(f != NULL && fwrite(disk, 1, SIZE, f) == SIZE && fclose(f) == 0, "the image");
		return 0;
	}
	if (argc == 3) {
		in_fd = atoi(argv[1]);
		out_fd = atoi(argv[2]);
	}
	CHECK(usbd_read(&c, 0, buf, 1) == -2, "a read before the first hello");
	CHECK(usbd_hello(&c) == 0 && c.size == SIZE && c.image != 0, "hello");
	reads(&c, 200);
	tries = 0;
	CHECK(usbd_read(&c, SIZE, buf, 1) == -2 && usbd_read(&c, UINT64_MAX, buf, 2) == -2 && usbd_read(&c, SIZE, buf, 0) == 0 && tries == 0, "past the end");
	/* what this side would not ask for is refused by the other */
	struct usbd_head a;
	CHECK(usbd_ask(&c, USBD_READ, SIZE - 1, buf, 2, &a) == -2 && a.what == USBD_E_RANGE, "a read past the end, asked all the same");
	CHECK(usbd_ask(&c, USBD_READ, UINT64_MAX, buf, 2, &a) == -2 && a.what == USBD_E_RANGE, "a sum that wraps");
	CHECK(usbd_ask(&c, 3, 0, buf, 0, &a) == -2 && a.what == USBD_E_ASK, "a question there is not");
	uint64_t was = c.image;
	c.image ^= 1;
	CHECK(usbd_ask(&c, USBD_READ, 0, buf, 10, &a) == -3 && a.what == USBD_E_IMAGE, "another image's question");
	c.image = was;
	if (in_fd >= 0) {
		printf("usb-disk-test: PASS (tools/usb-disk.py)\n");
		return 0;
	}
	trouble = 1;
	reads(&c, 3000);
	CHECK(c.again > 500 && c.thrown > 300, "the trouble was not there");
	trouble = 0;
	image++;                        /* another image on the computer after a replug */
	CHECK(usbd_read(&c, 0, buf, 10) == -3 && usbd_hello(&c) == -3, "another image was taken for the first");
	image--;
	bad_file = 5;
	CHECK(usbd_read(&c, 0, buf, 10) == -2, "a file that cannot be read");
	bad_file = 0;
	given_up = 1; tries = 0;
	CHECK(usbd_read(&c, 0, buf, 10) == -1, "the wait given up");
	printf("usb-disk-test: PASS (%llu questions asked again, %llu answers thrown away)\n", (unsigned long long)c.again, (unsigned long long)c.thrown);
	return 0;
}
