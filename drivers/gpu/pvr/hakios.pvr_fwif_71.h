/* SPDX-License-Identifier: MIT-0 */
/*
 * What the firmware of the PowerVR core 71.2.2448.1212 (the DXT in the Tensor G5) and the kernel share: where each
 * field is and how large each block is, for its interface version 41 (DDK 26.1). Numbers only, no code: the layout
 * the firmware was built with, as the Pixel 10 Pro port measured it from the vendor's dual MIT/GPL interface headers
 * (Anders Madsen, blazer_gpu_fwif.h and hmfw_s1_layout.h, MIT; see NOTICE). Another firmware has another table.
 */
#ifndef _HAKIOS_PVR_FWIF_71_H_
#define _HAKIOS_PVR_FWIF_71_H_

/* the GPU's reserved memory as the firmware divides it (offsets from its start) */
#define PVR71_RAW_SIZE          0x2000000u      /* all of it */
#define PVR71_MAIN_HEAP         0x200000u       /* after the firmware's private 2 MiB: blocks are given out from here */
#define PVR71_CONFIG_HEAP       0x1fd0000u      /* three blocks at fixed places the firmware computes itself: */
#define PVR71_CONFIG_STEP       0x10000u        /*   the connection, this OS's start data, the system's start data */
#define PVR71_VA_UNCACHED       0x40000000u     /* a block's address as the firmware names it: this, plus its offset */
#define PVR71_RAW_HEAP_VA       0xe1c0000000ULL /* the same memory as the GPU itself addresses it */

/* block sizes */
#define PVR71_SZ_CONNECTION     0x10u
#define PVR71_SZ_OSINIT         0x80u
#define PVR71_SZ_SYSINIT        0x3b8u
#define PVR71_SZ_CCB_CTL        0x10u
#define PVR71_SZ_KCCB_CMD       0x70u
#define PVR71_SZ_FWCCB_CMD      0x70u
#define PVR71_SZ_OSDATA         0x448u
#define PVR71_SZ_SYSDATA        0xf30u
#define PVR71_SZ_HWRINFO        0x9a0u
#define PVR71_SZ_TRACEBUF       0x1b8u
#define PVR71_SZ_RUNTIME_CFG    0x98u
#define PVR71_SZ_GPU_UTIL       0x2810u
#define PVR71_SZ_HWPERF_CFG     0x18u
#define PVR71_SZ_HWPERF_DATA    0x28u
#define PVR71_SZ_HWPERF_CTL     0x10u
#define PVR71_SZ_FAULT_PAGE     0x1000u
#define PVR71_KCCB_LOG2         10u             /* 1024 commands to the firmware, and as many return words */
#define PVR71_FWCCB_LOG2        5u              /* 32 from it */

/* the connection */
#define PVR71_CC_FW             0x0u
#define PVR71_CC_OS             0x4u
#define PVR71_OS_READY          1u
#define PVR71_FW_ACTIVE         2u

/* this OS's start data: 32-bit firmware addresses of its blocks */
#define PVR71_OI_KCCB_CTL       0x0u
#define PVR71_OI_KCCB           0x4u
#define PVR71_OI_KCCB_RTN       0x8u
#define PVR71_OI_FWCCB_CTL      0xcu
#define PVR71_OI_FWCCB          0x10u
#define PVR71_OI_HWRINFO        0x1cu
#define PVR71_OI_HWR_DUMP_LIMIT 0x20u
#define PVR71_OI_OSDATA         0x24u
#define PVR71_OI_HWPERF_DATA    0x70u
#define PVR71_OI_HWPERF_CFG     0x74u
#define PVR71_OI_GPU_UTIL       0x78u
#define PVR71_OI_HWPERF_CTL     0x7cu

/* the system's start data */
#define PVR71_SI_FAULT_PA       0x0u            /* 64-bit: a page for the GPU to read when it faults */
#define PVR71_SI_PDS_BASE       0x8u            /* 64-bit GPU addresses of the fixed heaps */
#define PVR71_SI_USC_BASE       0x10u
#define PVR71_SI_FBCDC_BASE     0x18u
#define PVR71_SI_FBCDC_LARGE    0x20u
#define PVR71_SI_TEXTURE_BASE   0x28u
#define PVR71_SI_PDS_INDIRECT   0x30u
#define PVR71_SI_RUNTIME_CFG    0x98u
#define PVR71_SI_TRACEBUF       0x9cu
#define PVR71_SI_SYSDATA        0xa0u
#define PVR71_SI_ALIGN_CHECKS   0xb0u
#define PVR71_SI_CORE_HZ        0xb4u
#define PVR71_SI_SOC_HZ         0xb8u
#define PVR71_SI_APM_MS         0xbcu
#define PVR71_SI_STARTED        0xc0u           /* the firmware sets it: it runs */
#define PVR71_SI_MARKER         0x148u
#define PVR71_SI_STARTED_TIME   0x14cu
#define PVR71_SI_COREMEM_DATA   0x150u          /* 64-bit GPU address of the firmware's "core memory" data section */

#define PVR71_PDS_BASE          0xda00000000ULL
#define PVR71_USC_BASE          0xe000000000ULL
#define PVR71_FBCDC_BASE        0xec00000000ULL
#define PVR71_FBCDC_LARGE_BASE  0xec40000000ULL
#define PVR71_TEXTURE_BASE      0xf000000000ULL
#define PVR71_PDS_INDIRECT_BASE 0xed00000000ULL

/* the run-time configuration */
#define PVR71_RC_APM_MS         0x0u
#define PVR71_RC_APM_PERSISTENT 0x8u
#define PVR71_RC_CORE_HZ        0xcu
#define PVR71_RC_SOC_HZ         0x10u
#define PVR71_RC_POW_UNITS      0x14u
#define PVR71_RC_RAC_UNITS      0x18u
#define PVR71_RC_HCS_MS         0x20u
#define PVR71_RC_WDG_US         0x24u
#define PVR71_HCS_MS            0xffffffffu
#define PVR71_WDG_US            0x1e8480u

/* a command ring's control block, and a command */
#define PVR71_CCB_WRITE         0x0u
#define PVR71_CCB_READ          0x4u
#define PVR71_CCB_MASK          0x8u
#define PVR71_CMD_TYPE          0x0u
#define PVR71_CMD_DATA          0x8u
#define PVR71_CMD_HEALTH        0x2abc006fu     /* "are you there": consumed, and marked executed */
#define PVR71_CMD_STATEFLAGS    0x2abc00ceu     /* with no flags to change: executed, changing nothing */
#define PVR71_RTN_EXECUTED      0x1u
#define PVR71_RTN_BUSY          0x2u            /* beside "executed": not yet, ask again */
#define PVR71_RTN_POLL_FAILURE  0x4u

/* the sizes and offsets the firmware checks its own against before it will start, in its order */
#define PVR71_ALIGN_KM          { 0x3b8, 0x0, 0x10, 0x50, 0x9c, 0xa0, 0x80, 0x0, 0x4, 0xc, 0x10, 0x24, 0x28, 0x3c0, 0x0, \
	                          0x1e0, 0x1e0, 0x0, 0x1e0, 0x0, 0x1e0, 0x68, 0x58, 0x4, 0xc, 0x0, 0x4, 0x8 }
#define PVR71_ALIGN_KM_N        28u
#define PVR71_ALIGN_UM_MAX      128u            /* room for the user side's list, left empty */

/* what the operating system and the firmware tell each other they can do (struct pvr_share's osdata) */
#define PVR71_OD_CONFIG         0x0u
#define PVR71_OD_TWO_CATALOGUES (1u << 18)      /* this side: a second catalogue is in each address space's block */
#define PVR71_OD_FIRMWARE       0x18u
#define PVR71_OD_FW_TWO         1u              /* the firmware: it uses that */

/*
 * What the system's own settings say to the firmware (struct pvr_share's sysdata). The bits are the published kernel
 * module's; which of them this chip runs with is what drew 3D on one (omamobile's Linux: GPL-2.0, facts only).
 */
#define PVR71_SD_CONFIG         0x0u
#define PVR71_SD_POWER_ISLANDS  (1u << 4)       /* shader units with nothing to do switched off */
#define PVR71_SD_FBCDC_31       (1u << 6)       /* the compressed pictures' layout */
#define PVR71_SD_ROADBLOCKS     (1u << 10)      /* a kind of work waits for the one before it: this core cannot overlap them */
#define PVR71_SD_PROFILE_MEDIUM (2u << 16)      /* how readily one kind of work makes way for another */
#define PVR71_SD_SETTINGS       (PVR71_SD_POWER_ISLANDS | PVR71_SD_FBCDC_31 | PVR71_SD_ROADBLOCKS | PVR71_SD_PROFILE_MEDIUM)

#endif /* _HAKIOS_PVR_FWIF_71_H_ */
