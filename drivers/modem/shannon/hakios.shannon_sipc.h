/* SPDX-License-Identifier: MIT-0 */
/*
 * hakios.shannon_sipc.h: how the Galaxy S9's AP and its Shannon CP lay out the memory they share. Plain C over bytes:
 * no kernel, no state; included by the driver's files and by its host tests (tools/modem/shannon-codec-test.sh). The
 * facts are the ones hakios.shannon.c's head comment gives (the phone's device tree and Samsung's kernel read as data,
 * nothing copied):
 *   - where this phone's raw queues are (the memory's first words are every Samsung modem's: hakios.sipc_mem.h);
 *   - the SBD ring table the AP writes at 2048 and the rings it gives each channel of this phone's device tree;
 *   - the zero-copy downlink slots of the "ZMC" region behind the IPC memory.
 * What is said through it is framed as hakios.sipc5.h says (drivers/modem/sipc, shared with the Pixel 10's modem).
 * Owns nothing at run time. Must not: touch registers, allocate, log.
 */
#ifndef HAKIOS_SHANNON_SIPC_H
#define HAKIOS_SHANNON_SIPC_H

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "hakios.shannon_hw.h"
#include "hakios.sipc5.h"
#include "hakios.sipc_mem.h"

/* the IPC memory: its first words are hakios.sipc_mem.h's; this phone's raw queues */
#define IPC_RAW_TX_BUF          12288u
#define IPC_RAW_TX_BYTES        2084864u
#define IPC_RAW_RX_BUF          2097152u
#define IPC_RAW_RX_BYTES        2097152u

#define SBD_DESC                2048u           /* the table, in the first 64 KB */
#define SBD_BUFFERS             65536u
#define SBD_MAX_CHANNELS        32
#define SBD_RB_CH               12u             /* u32 version, channels, counters' offset; then rb_ch[32] of 16 bytes */
#define SBD_RB_DESC             (SBD_RB_CH + SBD_MAX_CHANNELS * 16u)   /* rb_desc[32][2] of 20 bytes */
#define SBD_GLOBAL_BYTES        (SBD_RB_DESC + SBD_MAX_CHANNELS * 2u * 20u)

#define CH_FMT                  SIPC5_CH_FMT
#define CH_RFS                  SIPC5_CH_RFS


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

#endif /* HAKIOS_SHANNON_SIPC_H */
