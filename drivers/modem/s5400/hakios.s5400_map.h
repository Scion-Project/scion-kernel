/* SPDX-License-Identifier: MIT-0 */
/*
 * hakios.s5400_map.h: the Pixel 10's modem (Samsung's S5400, a chip of its own on the Tensor G5's first PCIe port) as numbers:
 * the memory it shares with the AP and the words in it. Numbers only. Sources: [t] the phone's own device tree, [k] Google's
 * published GPL kernel modules for it (radio/samsung/s5400), read as data. docs/pixel10-modem.md has each fact's source and how
 * sure it is.
 */
#ifndef HAKIOS_S5400_MAP_H
#define HAKIOS_S5400_MAP_H

#include "hakios.sipc_mem.h"

/* the four pieces of memory kept for it [t] */
#define S5400_SHARED            0xea400000ull   /* the queues, the control words, the boot images; its last third the GPS chip's firmware */
#define S5400_SHARED_SIZE       0x00c00000u
#define S5400_IPC_SIZE          0x00800000u     /* what of it is the queues' */
#define S5400_PACKETS           0xe8000000ull   /* hakios.pktproc.h's rings */
#define S5400_PACKETS_SIZE      0x02000000u
#define S5400_BOOTINFO          0xf6200000ull   /* the ROM's and the boot loader's words; also where its interrupts are written */
#define S5400_BOOTINFO_SIZE     0x00001000u
#define S5400_GNSS              0x00800000u     /* of S5400_SHARED: 0xeac00000 */
#define S5400_GNSS_SIZE         0x00400000u

/* of S5400_SHARED: the queues' buffers (their words: hakios.sipc_mem.h) [t] */
#define S5400_FMT_TX            0x00001000u
#define S5400_FMT_RX            0x00002000u
#define S5400_FMT_SIZE          0x00001000u
#define S5400_RAW_TX            0x00003000u
#define S5400_RAW_TX_SIZE       0x001fd000u
#define S5400_RAW_RX            0x00200000u
#define S5400_RAW_RX_SIZE       0x00200000u
#define S5400_BOOT_IMAGE        0x00010000u     /* where the ROM is told to fetch its next piece from [k] */

/* of S5400_SHARED: words [t], their use [k] */
#define S5400_AT_RADIOINFO      0x064u          /* where the radio's statistics lie: written before the start */
#define S5400_RADIOINFO         0x00400000u
#define S5400_AT_CAPABILITY     0x070u          /* where the capability words lie: the same */
#define S5400_AP_CAPABILITY(i)  (0x0a0u + 8u * (i))
#define S5400_CP_CAPABILITY(i)  (0x0a4u + 8u * (i))
#define S5400_CAPABILITIES      2u
#define S5400_CAN_PACKETS_UP    0x1u            /* of the first pair: packets go up through their rings too, not the byte queue [k] */
#define S5400_TO_CP             0x800u          /* the control word (hakios.sipc_ctl.h) to the modem ... */
#define S5400_TO_AP             0x804u          /* ... and from it */
#define S5400_STATUS_TO_CP      0x808u
#define S5400_STATUS_TO_AP      0x80cu
#define S5400_TIME              0x824u          /* seconds in the top 12 bits, microseconds in the low 20, written before the AP sleeps */
#define S5400_HANDOVER          0x82cu          /* where the hand-over block lies */

/* bits of S5400_STATUS_TO_CP [t] */
#define S5400_ST_SIMS_AT        14u             /* 2 bits: how many SIMs the tray takes, less one */
#define S5400_ST_CRASH_AT       23u             /* 4 bits: why the AP wants a crash */

#define S5400_MAGIC_BOOT        0xBDBDu         /* the first shared word while the modem starts, and when it is to stop [k] */

/* of S5400_BOOTINFO [k] */
#define S5400_BI_INTERRUPT      0x00u
#define S5400_BI_ERROR          0x08u
#define S5400_BI_STAGE          0x10u           /* a bit per step taken */
#define S5400_BI_IMAGE_LOW      0x14u
#define S5400_BI_IMAGE_HIGH     0x18u
#define S5400_BI_IMAGE_SIZE     0x1cu
#define S5400_BI_OTP            0x20u
#define S5400_BI_FLAG           0x30u
#define S5400_BI_SUBSTAGE       0x34u
#define S5400_BI_LOOPS          0x38u
#define S5400_BI_RECEIVED       0x3cu
#define S5400_BI_SIZE           0x40u
#define S5400_STAGE_FIRST       0x3fffu         /* the first piece fetched and running */
#define S5400_STAGE_BOTH        0xffffu         /* the second one too */

/* the doorbell: a word at the start of the endpoint's first BAR, this bit and the interrupt's number [t], [k] */
#define S5400_BELL              0x00010000u
#define S5400_BELL_MESSAGE      0u
#define S5400_BELL_WAKE         1u
#define S5400_BELL_STATUS       2u
#define S5400_BELL_LINK         14u

/* its configuration space's identity: the ROM's, as a Pixel 10 Pro's showed it (Anders Madsen's port, MIT; NOTICE) */
#define S5400_PCI_VENDOR        0x144du
#define S5400_PCI_DEVICE        0xa5a5u

/* the packets' rings [t] */
#define S5400_CP_BASE           0x20000000u     /* what the modem calls S5400_PACKETS */
#define S5400_DOWN_INFO         0x00000000u
#define S5400_DOWN_DESC         0x00001000u
#define S5400_DOWN_DESC_SIZE    0x000ff000u
#define S5400_DOWN_BUFFERS      0x00100000u
#define S5400_DOWN_BUFFERS_SIZE 0x01b00000u
#define S5400_DOWN_QUEUES       4u
#define S5400_DOWN_PACKET       0x630u
#define S5400_UP_INFO           0x01c00000u
#define S5400_UP_DESC           0x01c01000u
#define S5400_UP_DESC_SIZE      0x0008f000u
#define S5400_UP_BUFFERS        0x01c90000u
#define S5400_UP_BUFFERS_SIZE   0x00370000u
#define S5400_UP_QUEUES         2u
#define S5400_UP_PACKET         0x800u
#define S5400_UP_ACK_PACKET     0x400u          /* the first queue's: bare acknowledgements only [k] */

/* channels [t]; which queue one is in [k]: control messages and the maker's in FMT, everything else in RAW */
#define S5400_CH_RFS            0x29u
#define S5400_CH_IP             0xb5u           /* the first of 30 data contexts */
#define S5400_CH_IPS            30u
#define S5400_CH_GNSS           0xf0u
#define S5400_CH_BOOT           0xf1u
#define S5400_CH_IPC            0xf5u           /* and 0xf6: the second SIM's */
#define S5400_CH_OEM            0x81u
#define S5400_CH_OEMS           8u

static inline bool
s5400_channel_is_fmt(uint8_t channel)
{
	return channel == S5400_CH_IPC || channel == S5400_CH_IPC + 1 ||
	       (channel >= S5400_CH_OEM && channel < S5400_CH_OEM + S5400_CH_OEMS);
}

#endif /* HAKIOS_S5400_MAP_H */
