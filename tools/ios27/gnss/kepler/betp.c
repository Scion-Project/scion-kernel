/* SPDX-License-Identifier: MIT-0 */
/* betp.c: betp.h says what this is. */
#include "betp.h"
#include "le.h"

#include <string.h>

enum { SERVICE = 36, SERVICE_VERSION = 32 };    /* a service in a discovery's answer: UUID 16, name 16, version 4 */
enum { FROM_CHIP = 16, TO_CHIP = 20 };          /* a message's header each way */

static const uint8_t uuid[16] = {
	0xb4, 0x34, 0xc1, 0x4d, 0x9c, 0x66, 0x46, 0xc7, 0x8f, 0xf9, 0xf5, 0xd9, 0x10, 0xa4, 0xd2, 0xbd,
};

bool
chpp_app_read(const uint8_t *b, size_t n, struct chpp_app *a)
{
	if (n < CHPP_APP_HEADER) return false;
	*a = (struct chpp_app){ b[0], b[1] & 15, b[2], b[3], le16(b + 4) };
	return true;
}

size_t
chpp_app_write(uint8_t *b, const struct chpp_app *a)
{
	b[0] = a->handle;
	b[1] = a->type;
	b[2] = a->transaction;
	b[3] = a->error;
	put16(b + 4, a->command);
	return CHPP_APP_HEADER;
}

uint8_t
betp_handle(const uint8_t *services, size_t n)
{
	for (size_t i = 0; (i + 1) * SERVICE <= n && i < 256 - CHPP_FIRST_SERVICE; i++) {
		const uint8_t *s = services + i * SERVICE;

		if (memcmp(s, uuid, sizeof(uuid)) == 0 && s[SERVICE_VERSION] == 1) return (uint8_t)(CHPP_FIRST_SERVICE + i);
	}
	return 0;
}

size_t
betp_write(uint8_t *b, size_t cap, uint8_t handle, const struct betp_msg *m)
{
	struct chpp_app a = { handle, CHPP_CLIENT_NOTICE, 0, 0, BETP_TO_CHIP };
	uint8_t *h = b + CHPP_APP_HEADER;

	if (m->n > 0xffff || cap < CHPP_APP_HEADER + TO_CHIP + m->n) return 0;
	chpp_app_write(b, &a);
	memset(h, 0, TO_CHIP);          /* +8 not known, +12 and +14: no other message after this one */
	h[0] = m->mid;
	h[1] = m->sid;
	put16(h + 2, m->protocol);
	put32(h + 4, (uint32_t)m->n);
	put16(h + 16, TO_CHIP);
	put16(h + 18, (uint16_t)m->n);
	if (m->n != 0) memcpy(h + TO_CHIP, m->b, m->n);
	return CHPP_APP_HEADER + TO_CHIP + m->n;
}

/* one walk along the chain; take NULL: only whether it is one, and ends with the datagram */
static int
walk(const uint8_t *b, size_t n, void (*take)(void *, const struct betp_msg *), void *ctx)
{
	size_t at = 0;
	int count = 0;

	for (;;) {
		const uint8_t *h = b + at;
		size_t left = n - at, next, data, len;

		if (left < FROM_CHIP) return -1;
		next = le16(h + 8);
		data = le16(h + 12);
		len = le16(h + 14);
		if (data < FROM_CHIP || data + len > (next != 0 ? next : left) || next > left) return -1;
		if (take != NULL) {
			struct betp_msg m = { h[0], h[1], le16(h + 2), h + data, len };

			take(ctx, &m);
		}
		count++;
		if (next == 0) return data + len == left ? count : -1;
		at += next;
	}
}

int
betp_read(const uint8_t *b, size_t n, void (*take)(void *ctx, const struct betp_msg *m), void *ctx)
{
	return walk(b, n, NULL, NULL) < 0 ? -1 : walk(b, n, take, ctx);
}
