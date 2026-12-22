/* SPDX-License-Identifier: MIT-0 */
/*
 * FocalTech's FT3683U touch controller over SPI, reading only: its registers read, what it is said, one touch report
 * fetched. There is no way to write to the chip in this file: its settings, its firmware and its flash cannot be
 * reached from here, and neither can its boot loader, which is entered by a write. What a report means is
 * hakios.ft3683u_touch.h's.
 *
 * Plain C with no kernel headers; tools/ft3683u_test.c runs it against a model of the chip (tools/ft3683u-test.sh). The
 * includer gives the bus: one message is bytes out and, at the same time, bytes in, the select held throughout.
 *
 *   a read     out: register, 0xa0 (0x80 a read, 0x20 with a checksum), the length high and low, three empty bytes,
 *              then zeroes while n bytes and a two-byte checksum come in
 *   status     the fourth byte in, while the length's low byte goes out: bits 7 and 5 set mean it was not taken
 *   checksum   CRC-16 over the n bytes, reflected 0x1021 from 0xffff, no last exclusive-or, low byte first
 *
 * A line nobody drives reads as all zeroes or all ones. All ones fail the status and all zeroes the checksum, so a chip
 * without power is never taken for one that answers.
 *
 * Sources, read for the facts, no code taken: Google's driver for this chip as GrapheneOS mirrors it (kernel_pixel_6.12
 * at 5940a3171fc6, private/google-modules/touch/focaltech/ft3683u and ft3683u_p26: focaltech_spi.c, focaltech_common.h,
 * focaltech_core.c; GPL-2.0). Not run on a phone.
 */
#ifndef _HAKIOS_FT3683U_H_
#define _HAKIOS_FT3683U_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define FT3683U_READ            0xa0
#define FT3683U_STATUS_AT       3
#define FT3683U_STATUS_BAD      0xa0
#define FT3683U_DATA_AT         7
#define FT3683U_CRC_BYTES       2
#define FT3683U_READ_MAX        88              /* the most one read here asks for: a report */
#define FT3683U_TRIES           3
#define FT3683U_GAP_US          150             /* the select high between two messages */

#define FT3683U_REG_WORK_MODE   0x00            /* 0 normal, 0x40 the factory's */
#define FT3683U_REG_REPORT      0x01
#define FT3683U_REG_ID_LOW      0x9f
#define FT3683U_REG_ID_HIGH     0xa3
#define FT3683U_REG_POWER_MODE  0xa5            /* 3 asleep */
#define FT3683U_REG_FW_MAJOR    0xa6
#define FT3683U_REG_VENDOR      0xa8
#define FT3683U_REG_FW_MINOR    0xad

#define FT3683U_ID_HIGH         0x56
#define FT3683U_ID_LOW          0x72

struct ft3683u {
	const char *(*xfer)(void *ctx, const uint8_t *tx, uint8_t *rx, size_t n);       /* NULL when it went through */
	void (*wait_us)(void *ctx, uint32_t us);
	void *ctx;
};

struct ft3683u_info {
	uint8_t id_high, id_low, fw_major, fw_minor, vendor, work_mode, power_mode;
};

static inline uint16_t
ft3683u_crc(const uint8_t *data, size_t n)
{
	uint16_t crc = 0xffff;
	for (size_t i = 0; i < n; i++) {
		crc ^= data[i];
		for (int bit = 0; bit < 8; bit++) {
			crc = (crc & 1) ? (uint16_t)(crc >> 1) ^ 0x8408 : (uint16_t)(crc >> 1);
		}
	}
	return crc;
}

static inline const char *
ft3683u_read_once(const struct ft3683u *c, uint8_t reg, uint8_t *data, size_t n)
{
	uint8_t tx[FT3683U_DATA_AT + FT3683U_READ_MAX + FT3683U_CRC_BYTES] = { reg, FT3683U_READ, (uint8_t)(n >> 8), (uint8_t)n };
	uint8_t rx[sizeof(tx)] = { 0 };
	const char *why = c->xfer(c->ctx, tx, rx, FT3683U_DATA_AT + n + FT3683U_CRC_BYTES);
	if (why != NULL) {
		return why;
	}
	if (rx[FT3683U_STATUS_AT] & FT3683U_STATUS_BAD) {
		return "the touch chip did not take the read";
	}
	const uint8_t *in = rx + FT3683U_DATA_AT;
	if (ft3683u_crc(in, n) != (uint16_t)(in[n] | in[n + 1] << 8)) {
		return "what the touch chip sent does not match its checksum";
	}
	memcpy(data, in, n);
	return NULL;
}

/* n registers from reg on, or a report: NULL when they came whole, on the third try at the latest */
static inline const char *
ft3683u_read(const struct ft3683u *c, uint8_t reg, uint8_t *data, size_t n)
{
	const char *why = "too much for one read of the touch chip";
	if (n == 0 || n > FT3683U_READ_MAX) {
		return why;
	}
	for (unsigned try = 0; try < FT3683U_TRIES; try++) {
		why = ft3683u_read_once(c, reg, data, n);
		c->wait_us(c->ctx, FT3683U_GAP_US);
		if (why == NULL) {
			break;
		}
	}
	return why;
}

/* NULL when it is this chip with its firmware running; the fields read so far are filled in either way */
static inline const char *
ft3683u_identify(const struct ft3683u *c, struct ft3683u_info *info)
{
	const struct { uint8_t reg, *to; } fields[] = {
		{ FT3683U_REG_ID_HIGH, &info->id_high }, { FT3683U_REG_ID_LOW, &info->id_low },
		{ FT3683U_REG_FW_MAJOR, &info->fw_major }, { FT3683U_REG_FW_MINOR, &info->fw_minor },
		{ FT3683U_REG_VENDOR, &info->vendor }, { FT3683U_REG_WORK_MODE, &info->work_mode },
		{ FT3683U_REG_POWER_MODE, &info->power_mode },
	};
	const char *why = NULL;
	memset(info, 0, sizeof(*info));
	for (unsigned i = 0; why == NULL && i < sizeof(fields) / sizeof(fields[0]); i++) {
		why = ft3683u_read(c, fields[i].reg, fields[i].to, 1);
	}
	if (why == NULL && (info->id_high != FT3683U_ID_HIGH || info->id_low != FT3683U_ID_LOW)) {
		why = info->id_high == 0 && info->id_low == 0 ? "the touch chip answers without an ID: its firmware is not running" :
		    "the touch chip is not an FT3683U";
	}
	if (why == NULL && info->work_mode != 0) {
		why = "the touch chip is not in its normal mode";
	}
	return why;
}

#endif /* _HAKIOS_FT3683U_H_ */
