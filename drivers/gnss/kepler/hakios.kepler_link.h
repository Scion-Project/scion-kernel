/* SPDX-License-Identifier: MIT-0 */
/*
 * The Pixel 10's GNSS chip (Samsung's S5540, "KEPLER") on the wire, in plain C with no kernel headers, so that
 * tools/kepler_link_test.c runs it against a made-up chip on a computer (tools/kepler-link-test.sh). It moves bytes and
 * knows nothing of what they say.
 *
 * Two lines beside the SPI bus make it a two-way pipe, the phone always being the bus's master:
 *   the chip's line    high while the chip has bytes for the phone, and as its answer to the phone's line
 *   the phone's line   raised to say the phone wants the chip awake and listening
 *
 *   bytes from the chip   its line is high: the phone's line up for 100 us and down again, then 64 bytes at a time for as
 *                         long as the chip's line stays high; the pulse again before every 2048 bytes
 *   bytes to the chip     the phone's line up, the chip's line has to answer within 5 s, then one message of at most 4096
 *                         bytes, a multiple of four; what comes in meanwhile is the chip's and is handed up; the line down
 *
 * The chip shifts 32-bit words, the most significant bit first, so the four bytes of a word are on the wire last one
 * first. The bus's driver sends bytes, so they are turned round here.
 *
 * Sources: the lines, the times and the sizes are facts read from Google's GPL-2.0 driver (google-modules/soc/gs,
 * drivers/soc/google/gnssif_spi, android-16.0.0_r0.10); none of its code is here. Not run on a phone.
 */
#ifndef _HAKIOS_KEPLER_LINK_H_
#define _HAKIOS_KEPLER_LINK_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define KEPLER_SPI_HZ           3125000u        /* the stock device tree's spi-max-frequency */
#define KEPLER_CHUNK            64u
#define KEPLER_BURST            2048u           /* a pulse of the phone's line before each */
#define KEPLER_TURN             16384u          /* then the other direction gets a look in, whatever the chip's line says */
#define KEPLER_SEND_MAX         4096u
#define KEPLER_PULSE_US         100u
#define KEPLER_LOOK_US          200u            /* between two looks at the chip's line while it is waited for */
#define KEPLER_ANSWER_US        5000000u
#define KEPLER_NOTHING_MAX      2048u           /* that many bytes all ones or all zeros in a row: nobody is driving the wire */

enum kepler_end {
	KEPLER_DONE,
	KEPLER_SILENT,                          /* the chip's line never answered: it is not running, or asleep for good */
	KEPLER_NOBODY,                          /* its line is high and the wire says nothing */
	KEPLER_FAULT,                           /* the bus or a pad failed; *why says how */
	KEPLER_REFUSED,                         /* no bytes, or too many */
};

struct kepler_link {
	/* each NULL when done, else why not */
	const char *(*chip_line)(void *ctx, bool *high);
	const char *(*our_line)(void *ctx, bool high);
	const char *(*shift)(void *ctx, const uint8_t *out, uint8_t *in, size_t n);     /* out NULL: zeros */
	void (*wait_us)(void *ctx, uint32_t us);
	void (*got)(void *ctx, const uint8_t *bytes, size_t n);
	void *ctx;
	uint8_t out[KEPLER_SEND_MAX], in[KEPLER_SEND_MAX];      /* one message as it is on the wire */
};

/* the bytes of each 32-bit word the other way round; n is a multiple of four */
static inline void
kepler_turn_words(uint8_t *b, size_t n)
{
	for (size_t i = 0; i + 4 <= n; i += 4) {
		uint8_t b0 = b[i], b1 = b[i + 1];
		b[i] = b[i + 3];
		b[i + 1] = b[i + 2];
		b[i + 2] = b1;
		b[i + 3] = b0;
	}
}

/* n bytes of one value, 0x00 or 0xff: a wire nobody drives reads like that */
static inline bool
kepler_nothing(const uint8_t *b, size_t n)
{
	if (b[0] != 0x00 && b[0] != 0xff) {
		return false;
	}
	for (size_t i = 1; i < n; i++) {
		if (b[i] != b[0]) {
			return false;
		}
	}
	return true;
}

/*
 * What the chip has to say, handed to got() as it comes; *n is how many bytes, 0 when its line is low. At most
 * KEPLER_TURN bytes, so that a chip that never stops still lets the phone speak.
 */
static inline enum kepler_end
kepler_receive(struct kepler_link *l, size_t *n, const char **why)
{
	enum kepler_end end = KEPLER_DONE;
	bool high = false;
	size_t nothing = 0;

	*n = 0;
	*why = l->chip_line(l->ctx, &high);
	while (*why == NULL && high && *n < KEPLER_TURN) {
		if (*n % KEPLER_BURST == 0) {
			*why = l->our_line(l->ctx, true);
			if (*why != NULL) {
				break;
			}
			l->wait_us(l->ctx, KEPLER_PULSE_US);
			*why = l->our_line(l->ctx, false);
			if (*why != NULL) {
				break;
			}
		}
		*why = l->shift(l->ctx, NULL, l->in, KEPLER_CHUNK);
		if (*why != NULL) {
			break;
		}
		nothing = kepler_nothing(l->in, KEPLER_CHUNK) ? nothing + KEPLER_CHUNK : 0;
		if (nothing >= KEPLER_NOTHING_MAX) {
			end = KEPLER_NOBODY;
			break;
		}
		kepler_turn_words(l->in, KEPLER_CHUNK);
		l->got(l->ctx, l->in, KEPLER_CHUNK);
		*n += KEPLER_CHUNK;
		*why = l->chip_line(l->ctx, &high);
	}
	if (*why != NULL) {
		(void)l->our_line(l->ctx, false);
		return KEPLER_FAULT;
	}
	return end;
}

/* n bytes to the chip, filled up with zeros to a multiple of four. The phone's line is down when it returns, always. */
static inline enum kepler_end
kepler_send(struct kepler_link *l, const uint8_t *bytes, size_t n, const char **why)
{
	size_t whole = (n + 3) & ~(size_t)3;
	bool high = false;

	*why = NULL;
	if (n == 0 || n > KEPLER_SEND_MAX) {
		return KEPLER_REFUSED;
	}
	for (size_t i = 0; i < whole; i++) {
		l->out[i] = i < n ? bytes[i] : 0;
	}
	kepler_turn_words(l->out, whole);
	*why = l->our_line(l->ctx, true);
	for (uint32_t waited = 0; *why == NULL; waited += KEPLER_LOOK_US) {
		*why = l->chip_line(l->ctx, &high);
		if (*why != NULL || high || waited >= KEPLER_ANSWER_US) {
			break;
		}
		l->wait_us(l->ctx, KEPLER_LOOK_US);
	}
	if (*why == NULL && high) {
		*why = l->shift(l->ctx, l->out, l->in, whole);
		if (*why == NULL) {
			kepler_turn_words(l->in, whole);
			l->got(l->ctx, l->in, whole);
		}
	}
	const char *down = l->our_line(l->ctx, false);
	if (*why == NULL) {
		*why = down;
	}
	return *why != NULL ? KEPLER_FAULT : high ? KEPLER_DONE : KEPLER_SILENT;
}

#endif /* _HAKIOS_KEPLER_LINK_H_ */
