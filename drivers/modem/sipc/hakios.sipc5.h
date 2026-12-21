/* SPDX-License-Identifier: MIT-0 */
/*
 * hakios.sipc5.h: a SIPC5 frame, the way an AP and a Samsung modem frame what they say to each other whatever carries
 * it (the Galaxy S9's shared memory, the Pixel 10's PCIe link). Plain C over bytes: no kernel, no state; included by
 * each modem's driver and by the host test (tools/modem/sipc-test.sh).
 *   - a frame: a byte 0xF8 (bit 1: a longer header, bit 0 with it: a multi-frame header), the channel, a 16-bit length
 *     (a 32-bit one in the long header), the message;
 *   - a control message (channel 235), an answer on the file channel (245);
 *   - the boot loader's 8-byte frames (0xFC, channel 215).
 * The facts are from the phones' device trees and Samsung's kernel read as data; nothing copied. It was part of
 * hakios.shannon_sipc.h, the S9's, and is the same code moved. Owns nothing at run time. Must not: touch registers,
 * allocate, log.
 */
#ifndef HAKIOS_SIPC5_H
#define HAKIOS_SIPC5_H

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define SIPC5_CH_BOOT           215
#define SIPC5_CH_FMT            235
#define SIPC5_CH_RFS            245

/* a SIPC5 frame's first byte: the marker's five high bits */
static inline bool
sipc5_is_frame(const uint8_t *f)
{
	return (f[0] & 0xf8) == 0xf8;
}

/* the header's length of a frame of n bytes: 4; 6 with bit 1 (a 32-bit length); 5 with bits 1 and 0 (multi-frame) */
static inline uint32_t
sipc5_hdr_len(const uint8_t *f, uint32_t n)
{
	return n >= 1 && (f[0] & 2) ? ((f[0] & 3) == 3 ? 5 : 6) : 4;
}

/* the length a frame's header says it has (its header included), for a header of hdr bytes (n >= 6 read) */
static inline uint32_t
sipc5_total(const uint8_t *f, uint32_t hdr)
{
	return hdr == 6 ? (uint32_t)(f[2] | f[3] << 8 | f[4] << 16) | (uint32_t)f[5] << 24 : (uint32_t)(f[2] | f[3] << 8);
}

/* a control message (channel 235) of n data bytes into frame: the group, the number in it, the type, our sequence;
 * the frame's length is returned (4 + 7 + n) */
static inline uint32_t
sipc5_fmt_frame(uint8_t *frame, uint8_t seq, uint8_t group, uint8_t index, uint8_t type, const uint8_t *data, uint16_t n)
{
	uint16_t len = (uint16_t)(7 + n);

	frame[0] = 0xf8;
	frame[1] = SIPC5_CH_FMT;
	frame[2] = (uint8_t)(4 + len);
	frame[3] = (uint8_t)((4u + len) >> 8);
	frame[4] = (uint8_t)len;
	frame[5] = (uint8_t)(len >> 8);
	frame[6] = seq;
	frame[7] = 0;
	frame[8] = group;
	frame[9] = index;
	frame[10] = type;
	if (n != 0) {
		memcpy(frame + 11, data, n);
	}
	return 4u + len;
}

/* an answer on the file channel (245): Samsung IPC's RFS header (a 32-bit length counting itself, the command, the
 * request's id) and n bytes of body; the frame's length is returned (4 + 6 + n) */
static inline uint32_t
sipc5_rfs_frame(uint8_t *frame, uint8_t cmd, uint8_t id, const uint8_t *body, uint32_t n)
{
	uint32_t len = 6 + n;

	frame[0] = 0xf8;
	frame[1] = SIPC5_CH_RFS;
	frame[2] = (uint8_t)(4 + len);
	frame[3] = (uint8_t)((4 + len) >> 8);
	frame[4] = (uint8_t)len;
	frame[5] = (uint8_t)(len >> 8);
	frame[6] = (uint8_t)(len >> 16);
	frame[7] = (uint8_t)(len >> 24);
	frame[8] = cmd;
	frame[9] = id;
	if (n != 0) {
		memcpy(frame + 10, body, n);
	}
	return 4 + len;
}

/* a boot loader frame: 0xFC, channel 215, length 8, then the 32-bit word */
static inline void
sipc5_boot_frame(uint8_t frame[8], uint32_t word)
{
	frame[0] = 0xfc;
	frame[1] = SIPC5_CH_BOOT;
	frame[2] = 8;
	frame[3] = 0;
	frame[4] = (uint8_t)word;
	frame[5] = (uint8_t)(word >> 8);
	frame[6] = (uint8_t)(word >> 16);
	frame[7] = (uint8_t)(word >> 24);
}

/* is an 8-byte frame from the boot loader's queue one of its frames? */
static inline bool
sipc5_is_boot_frame(const uint8_t frame[8])
{
	return (frame[0] & 0xf8) == 0xf8 && frame[1] == SIPC5_CH_BOOT;
}

#endif /* HAKIOS_SIPC5_H */
