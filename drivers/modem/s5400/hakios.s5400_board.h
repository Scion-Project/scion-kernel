/* SPDX-License-Identifier: MIT-0 */
/*
 * hakios.s5400_board.h: which radio parts this phone has, what modem.bin's folder says for them, and the block of facts the
 * modem is handed before it starts. Plain C over bytes: no kernel, no state. Host test: tools/modem/s5400-codec-test.sh.
 *
 * TWO FIELDS OF THE BLOCK ARE THE PHONE'S IDENTITY, two more kinds of bytes its boot loader's signature. They are bytes to be
 * passed on, from the boot loader's own tree to the modem, as Android does it: struct s5400_opaque only points at them, and
 * s5400_handover() is the one place that copies them. They are never read as text, changed, made up, kept, shown or logged, not
 * even their length; a missing one stops the start, and is not replaced by zeros.
 *
 * The facts are from a separate reader's page on the phone's own files (docs/pixel10-modem.md).
 */
#ifndef HAKIOS_S5400_BOARD_H
#define HAKIOS_S5400_BOARD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

struct s5400_board {
	uint32_t platform, product, stage, major, minor, variant, rf_sku, modem_hw, rf_sub, rf_cfg;
};

static inline bool
s5400_hex(const char *text, size_t length, uint32_t digits, size_t *at, uint32_t *value)
{
	*value = 0;
	for (uint32_t i = 0; i < digits; i++, (*at)++) {
		char c = *at < length ? text[*at] : 0;

		if (c >= '0' && c <= '9') {
			*value = *value << 4 | (uint32_t)(c - '0');
		} else if ((c | 0x20) >= 'a' && (c | 0x20) <= 'f') {
			*value = *value << 4 | (uint32_t)((c | 0x20) - 'a' + 10);
		} else {
			return false;
		}
	}
	return true;
}

/* the boot loader's hardware number ("0x" and 32 digits, fields by place) taken apart; false: it is not one */
static inline bool
s5400_board_of(const char *text, size_t length, struct s5400_board *b)
{
	const struct {
		uint32_t digits, *to;
	} fields[] = {
		{ 4, &b->platform }, { 2, &b->product }, { 2, &b->stage }, { 4, &b->major }, { 2, &b->minor }, { 2, &b->variant },
		{ 2, &b->rf_sku }, { 2, &b->modem_hw }, { 4, &b->rf_sub }, { 8, &b->rf_cfg },
	};
	size_t at = 2;

	if (length < 34 || text[0] != '0' || (text[1] | 0x20) != 'x') {
		return false;
	}
	for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); i++) {
		if (!s5400_hex(text, length, fields[i].digits, &at, fields[i].to)) {
			return false;
		}
	}
	return true;
}

struct s5400_opaque {
	const uint8_t *id[2];                   /* the two 16-byte fields that are the phone's */
	uint32_t id_length[2];
	const uint8_t *signature;               /* the 64-byte one */
	uint32_t signature_length;
};

#define S5400_HANDOVER_SIZE     161u
#define S5400_ID_FIELD          16u
#define S5400_SIGNATURE_FIELD   64u

/* a field is given when there is something in it: one of zeros is what a phone without it would show */
static inline bool
s5400_given(const uint8_t *bytes, uint32_t length)
{
	uint8_t any = 0;

	for (uint32_t i = 0; bytes != NULL && i < length; i++) {
		any |= bytes[i];
	}
	return any != 0;
}

/* the block; NULL, or what is missing (then nothing of it is to be used) */
static inline const char *
s5400_handover(const struct s5400_board *b, uint32_t modem_flag, uint32_t rfid, uint32_t hwinfo, const struct s5400_opaque *o,
    uint8_t block[S5400_HANDOVER_SIZE])
{
	const uint32_t words[16] = {
		1, b->platform, hwinfo, b->major, b->minor, b->rf_sku, b->modem_hw, 0,
		0 /* the NV files are as they were */, modem_flag, b->rf_sub, rfid, b->product, b->stage, b->variant, 0,
	};

	memset(block, 0, S5400_HANDOVER_SIZE);
	for (uint32_t i = 0; i < 2; i++) {
		if (!s5400_given(o->id[i], o->id_length[i])) {
			return "one of the phone's own fields is missing";
		}
	}
	if (!s5400_given(o->signature, o->signature_length)) {
		return "the boot loader's signature field is missing";
	}
	memcpy(block, words, sizeof(words));
	for (uint32_t i = 0; i < 2; i++) {
		memcpy(block + 0x40 + S5400_ID_FIELD * i, o->id[i], o->id_length[i] < S5400_ID_FIELD ? o->id_length[i] : S5400_ID_FIELD);
	}
	memcpy(block + 0x60, o->signature, o->signature_length < S5400_SIGNATURE_FIELD ? o->signature_length : S5400_SIGNATURE_FIELD);
	return NULL;
}

#endif /* HAKIOS_S5400_BOARD_H */
