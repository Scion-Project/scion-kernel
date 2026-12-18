/* SPDX-License-Identifier: MIT-0 */
/*
 * hakios.shannon_sipc.h: how the Galaxy S9's AP and its Shannon CP lay out the memory they share and frame what they
 * say through it. Plain C over bytes: no kernel, no state; included by the driver's files and by its host tests
 * (tools/modem/shannon-codec-test.sh). The facts are the ones hakios.shannon.c's head comment gives (the phone's device
 * tree and Samsung's kernel read as data, nothing copied):
 *   - the IPC memory's first words (magic, access, the old raw queues' head and tail words) and where the raw queues are;
 *   - the SBD ring table the AP writes at 2048 and the rings it gives each channel of this phone's device tree;
 *   - the zero-copy downlink slots of the "ZMC" region behind the IPC memory;
 *   - a SIPC5 frame: a byte 0xF8 (bit 1: a longer header, bit 0 with it: a multi-frame header), the channel, a 16-bit
 *     length (a 32-bit one in the long header), the message; the boot loader's 8-byte frames (0xFC, channel 215).
 * Owns nothing at run time. Must not: touch registers, allocate, log.
 */
#ifndef HAKIOS_SHANNON_SIPC_H
#define HAKIOS_SHANNON_SIPC_H

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "hakios.shannon_hw.h"

/* the IPC memory */
#define IPC_MAGIC               0
#define IPC_ACCESS              4
#define IPC_RAW_TX_HEAD         24
#define IPC_RAW_TX_TAIL         28
#define IPC_RAW_RX_HEAD         32
#define IPC_RAW_RX_TAIL         36
#define IPC_RAW_TX_BUF          12288u
#define IPC_RAW_TX_BYTES        2084864u
#define IPC_RAW_RX_BUF          2097152u
#define IPC_RAW_RX_BYTES        2097152u
#define MAGIC_BOOT              0x424F4F54u
#define MAGIC_IPC               0xAAu

#define SBD_DESC                2048u           /* the table, in the first 64 KB */
#define SBD_BUFFERS             65536u
#define SBD_MAX_CHANNELS        32
#define SBD_RB_CH               12u             /* u32 version, channels, counters' offset; then rb_ch[32] of 16 bytes */
#define SBD_RB_DESC             (SBD_RB_CH + SBD_MAX_CHANNELS * 16u)   /* rb_desc[32][2] of 20 bytes */
#define SBD_GLOBAL_BYTES        (SBD_RB_DESC + SBD_MAX_CHANNELS * 2u * 20u)

#define CH_BOOT                 215
#define CH_FMT                  235
#define CH_RFS                  245


/* the channels of this phone's device tree that get a ring, in its order (the ones for other regions left out) */
static const struct ring_cfg {
	uint16_t ch;
	uint16_t ul_len, ul_size, dl_len, dl_size;
	const char *name;
} __attribute__((unused)) ring_cfgs[] = {
	{ 35, 16, 2048, 16, 2048, "cass" },
	{ CH_FMT, 16, 4096, 32, 4096, "ipc0" },
	{ 236, 16, 4096, 32, 4096, "ipc1" },
	{ CH_RFS, 16, 2048, 512, 2048, "rfs0" },
	{ 1, 32, 2048, 64, 2048, "csd" },
	{ 25, 16, 2048, 16, 2048, "router" },
	{ 28, 16, 2048, 128, 2048, "dm0" },
	{ 10, 256, 2048, 256, 2048, "data, high priority" },
	{ 11, 512, 2048, 2048, 8, "data" },     /* its downlink ring holds addresses of ZMC buffers: none given here */
};
#define NRINGS                  (sizeof(ring_cfgs) / sizeof(ring_cfgs[0]))
#define RING_RFS                3u              /* ring_cfgs' "rfs0" */
#define RING_HIPRIO             7u              /* ring_cfgs' "data, high priority": ordinary buffers both ways */
#define RING_DATA               8u              /* ring_cfgs' "data": up ordinary buffers, down the zero-copy slots */
#define CH_PDP0                 10u             /* context 1's channel */
#define ZMB_OFFSET              CP_IPC_BYTES    /* the "ZMC" region is right behind the IPC memory */
#define ZMB_BYTES               0x00b00000u
#define ZMB_CELL                4096u
#define ZMB_HEADROOM            64u

/* where slot k's packet goes, counted from the IPC memory's start */
static inline uint32_t
zc_offset(uint32_t slot)
{
	return ZMB_OFFSET + slot * ZMB_CELL + ZMB_HEADROOM;
}

/* a SIPC5 frame's first byte: the marker's five high bits */
static inline bool
shannon_sipc_is_frame(const uint8_t *f)
{
	return (f[0] & 0xf8) == 0xf8;
}

/* the header's length of a frame of n bytes: 4; 6 with bit 1 (a 32-bit length); 5 with bits 1 and 0 (multi-frame) */
static inline uint32_t
shannon_sipc_hdr_len(const uint8_t *f, uint32_t n)
{
	return n >= 1 && (f[0] & 2) ? ((f[0] & 3) == 3 ? 5 : 6) : 4;
}

/* the length a frame's header says it has (its header included), for a header of hdr bytes (n >= 6 read) */
static inline uint32_t
shannon_sipc_total(const uint8_t *f, uint32_t hdr)
{
	return hdr == 6 ? (uint32_t)(f[2] | f[3] << 8 | f[4] << 16) | (uint32_t)f[5] << 24 : (uint32_t)(f[2] | f[3] << 8);
}

/* a control message (channel 235) of n data bytes into frame: the group, the number in it, the type, our sequence;
 * the frame's length is returned (4 + 7 + n) */
static inline uint32_t
shannon_sipc_fmt_frame(uint8_t *frame, uint8_t seq, uint8_t group, uint8_t index, uint8_t type, const uint8_t *data,
    uint16_t n)
{
	uint16_t len = (uint16_t)(7 + n);

	frame[0] = 0xf8;
	frame[1] = CH_FMT;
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
shannon_sipc_rfs_frame(uint8_t *frame, uint8_t cmd, uint8_t id, const uint8_t *body, uint32_t n)
{
	uint32_t len = 6 + n;

	frame[0] = 0xf8;
	frame[1] = CH_RFS;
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
shannon_sipc_boot_frame(uint8_t frame[8], uint32_t word)
{
	frame[0] = 0xfc;
	frame[1] = CH_BOOT;
	frame[2] = 8;
	frame[3] = 0;
	frame[4] = (uint8_t)word;
	frame[5] = (uint8_t)(word >> 8);
	frame[6] = (uint8_t)(word >> 16);
	frame[7] = (uint8_t)(word >> 24);
}

/* is an 8-byte frame from the boot loader's queue one of its frames? */
static inline bool
shannon_sipc_is_boot_frame(const uint8_t frame[8])
{
	return (frame[0] & 0xf8) == 0xf8 && frame[1] == CH_BOOT;
}

#endif /* HAKIOS_SHANNON_SIPC_H */
