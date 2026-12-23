/* SPDX-License-Identifier: MIT-0 */
/*
 * What the firmware of the PowerVR core 71.2.2448.1212 reads and writes to run work: contexts, their rings, the
 * commands in them, and the messages it sends back. Numbers only, as hakios.pvr_fwif_71.h, which has the rest; for the
 * same interface version 41 (DDK 26.1) and no other.
 *
 * Source: the Pixel 10 Pro port's measurements of the vendor's dual MIT/GPL interface headers (Anders Madsen,
 * CCB-KICK.md, FENCE-UFO.md, FIRMWARE.md and hmfw_vendor_layout.h, MIT; see NOTICE), and the fields of the
 * "forget" command and of the reset message read in those headers again.
 */
#ifndef _HAKIOS_PVR_FWIF_71_JOB_H_
#define _HAKIOS_PVR_FWIF_71_JOB_H_

/* an address space as the firmware is told of it */
#define PVR71_SZ_MEMCTX         0x40u
#define PVR71_MC_ROOT_PA        0x0u            /* 64-bit: the catalogue's address in memory, not one the GPU maps */
#define PVR71_MC_REGISTER_SET   0x8u
#define PVR71_MC_NO_SET         0xffffffffu     /* the firmware picks one when the context runs */

/* a context: one queue of work for one of the GPU's engines */
#define PVR71_SZ_CONTEXT        0x1e0u
#define PVR71_CX_RING_CTL       0x0u
#define PVR71_CX_RING           0x4u
#define PVR71_CX_RING_VA        0x8u            /* 64-bit: the ring again, as the GPU addresses the reserved range */
#define PVR71_CX_STATE          0x10u           /* 16 bytes for a job of an engine that is interrupted */
#define PVR71_CX_FLAGS          0x24u
#define PVR71_CX_FLAGS_STOCK    0x2u            /* "has a deferral count" */
#define PVR71_CX_DEADLINE       0x48u           /* ms a job may take before the firmware resets the core for it */
#define PVR71_CX_WAITS_ON       0x60u           /* the fence it last found closed: an address and a value */
#define PVR71_CX_MEMCTX         0x68u
#define PVR71_CX_ID             0x6cu
#define PVR71_CX_NAME           0x78u
#define PVR71_CX_NAME_LEN       16u
#define PVR71_CX_ENGINE         0xe0u
#define PVR71_ENGINE_NONE       0u              /* the firmware itself: fences and updates, no work */
#define PVR71_ENGINE_COMPUTE    4u

/* its ring's control block; offsets in bytes */
#define PVR71_SZ_RING_CTL       0x20u
#define PVR71_RG_WRITE          0x0u            /* the firmware's copy of what the kick said: never written here */
#define PVR71_RG_READ           0x4u            /* the next command to run */
#define PVR71_RG_FENCED         0x8u            /* how far the fences are open */
#define PVR71_RG_MASK           0xcu
#define PVR71_RING_SIZE         0x2000u

/* a command in the ring: these four words, then its payload */
#define PVR71_SZ_HEAD           0x10u
#define PVR71_JOB_FENCE         0x2abc00d4u     /* pairs of an address and a value: wait till each holds its value */
#define PVR71_JOB_UPDATE        0x2abc00d5u     /* ... write each */
#define PVR71_JOB_PADDING       0x2abc00ddu     /* the rest of the ring is not used: go on at its start */
#define PVR71_JOB_NOTHING       0x2abc80d2u
#define PVR71_JOB_COMPUTE       0x2abc80cdu
#define PVR71_FENCES_MAX        64u

/* commands on the kernel's ring for this; the payloads start at PVR71_CMD_DATA */
#define PVR71_CMD_KICK          0x2abc0065u     /* context, new write offset, mask, how many cleanups (0) and those */
#define PVR71_CMD_FORGET        0x2abc0066u     /* the MMU's memory of page tables: what, then an address and the value to put there */
#define PVR71_FORGET_ALL        0x807u          /* tables, directories, catalogues, in every address space */
#define PVR71_CMD_WRITE_BACK    0x2abc0068u     /* the GPU's cache to memory: a context, of what, an address and how much */
#define PVR71_WRITE_BACK_CONTEXT 0x100u         /* ... what that context's jobs wrote, kept in the cache as well */
#define PVR71_WRITE_BACK_DROP   0x1u            /* ... and nothing kept; without a context and an address, of everything */
#define PVR71_CMD_POWER         0x2abc00c8u     /* what, and whether it may be refused */
#define PVR71_POWER_OFF         1u

/* the firmware's messages, and where their fields are */
#define PVR71_MSG_ZS_BACK       0x2abc0065u
#define PVR71_MSG_ZS_UNBACK     0x2abc0066u
#define PVR71_MSG_LIST_GROW     0x2abc0067u
#define PVR71_MSG_LIST_REBUILD  0x2abc0068u
#define PVR71_MSG_RESET         0x2abc0069u
#define PVR71_MSG_DUMP          0x2abc006au
#define PVR71_MSG_STATS         0x2abc006bu
#define PVR71_MSG_CLOCK         0x2abc006cu
#define PVR71_MSG_RESTART       0x2abc006du
#define PVR71_MSG_FW_FAULT      0x2abc0070u
#define PVR71_MR_CONTEXT        0x8u            /* of a reset: which context, why, on which engine, which job */
#define PVR71_MR_REASON         0xcu
#define PVR71_MR_ENGINE         0x10u
#define PVR71_MR_JOB            0x14u
#define PVR71_MR_FLAGS          0x18u
#define PVR71_MR_PAGE_FAULT     1u
#define PVR71_MR_EVERYONE       2u
#define PVR71_MR_ROOT_PA        0x20u           /* 64-bit: whose page tables, then two words of the MMU's own status */
#define PVR71_MR_MMU            0x28u
#define PVR71_MF_ADDRESS        0x8u            /* of a fault of its own: where */

/* what the firmware says of itself, in the system's data block */
#define PVR71_SD_POWER          0x8u            /* 0: off */
#define PVR71_SD_FAULTS         0xdb0u
#define PVR71_SD_STATE          0xde8u
#define PVR71_STATE_RESETTING   0x2u
#define PVR71_STATE_LOCKUP      0x8u
#define PVR71_STATE_FAULT       0x40u
#define PVR71_STATE_RESTART     0x80u
#define PVR71_STATE_BAD         (PVR71_STATE_RESETTING | PVR71_STATE_LOCKUP | PVR71_STATE_FAULT | PVR71_STATE_RESTART)

#endif /* _HAKIOS_PVR_FWIF_71_JOB_H_ */
