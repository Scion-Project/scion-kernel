// SPDX-License-Identifier: MIT-0
/*
 * drivers/media/wave6/hakios.wave6_regs.h: the registers of a Chips&Media Wave6 video codec as the Tensor G5 has it
 * ("codec3p", google,vpu), and what is in them. Numbers only.
 *
 * Two public drivers were read for this, as documentation; no code of either is here:
 *   [G]  Google's for the Pixel 10 (drivers/video/codec3p, GPL-2.0; its wave6_regdefine.h is LGPL-2.1 or BSD-3): the
 *        addresses. Everything below that is an address is from here.
 *   [N]  NXP's for the i.MX95 (drivers/media/platform/chips-media/wave6 in linux-imx, GPL-2.0 or BSD-3): what the
 *        fields of a register mean. Google's kernel driver passes register values through from a closed library in
 *        user space and says little of them.
 * The two maps agree on 165 shared names. Where they do not (the display buffer's addresses, the timestamps, the result
 * of a decode's release list) [G] is used, and docs/ios27/VIDEO-LGA.md lists it. The fields are [N]'s, of a sibling
 * core with another firmware: until this has run on a Pixel 10 each of them is an expectation.
 */
#ifndef HAKIOS_WAVE6_REGS_H
#define HAKIOS_WAVE6_REGS_H

/* ---- the block, outside any command ---- */
#define W6_VCPU_PC              0x004u          /* where the block's own processor is */
#define W6_VINT_REASON_CLR      0x034u          /* write the reasons back to acknowledge them */
#define W6_HOST_INT_REQ         0x038u          /* 1: a command is there */
#define W6_VINT_CLEAR           0x03cu          /* 1: and take the interrupt line down */
#define W6_VINT_ENABLE          0x048u
#define W6_VINT_REASON          0x04cu
#define W6_CORE_START           0x06cu          /* 1: the block's processor starts */
#define W6_CMD_BUSY             0x070u          /* 1: a command is being taken */
#define W6_HALT_STATUS          0x074u
#define W6_VCPU_STATUS          0x078u
#define W6_VPU_BUSY             0x07cu
#define W6_VCPU_CONFIG          0x09cu

/* ---- a command's envelope ---- */
#define W6_COMMAND              0x200u
#define W6_OPTION               0x204u          /* what it is depends on the command */
#define W6_RET_SUCCESS          0x208u
#define W6_RET_FAIL_REASON      0x20cu
#define W6_INSTANCE             0x210u          /* codec << 16 | instance */
#define W6_CMD_DONE_INST        0x21cu          /* with an interrupt: bit i, instance i is done */
#define W6_RET_INSTANCE_ID      0x220u          /* after CREATE */
#define W6_QUEUE_STATUS         0x22cu

/* W6_COMMAND */
#define W6_CMD_INIT             0x0001u
#define W6_CMD_WAKEUP           0x0002u
#define W6_CMD_SLEEP            0x0004u
#define W6_CMD_CREATE           0x0008u
#define W6_CMD_FLUSH            0x0010u
#define W6_CMD_DESTROY          0x0020u
#define W6_CMD_INIT_SEQ         0x0040u
#define W6_CMD_SET_FB           0x0080u
#define W6_CMD_PICTURE          0x0100u         /* decode one, encode one */
#define W6_CMD_ENC_SET_PARAM    0x0200u
#define W6_CMD_DEC_SET_DISP     0x0400u
#define W6_CMD_QUERY            0x4000u

/* W6_OPTION of W6_CMD_QUERY */
#define W6_QUERY_INFO           0u
#define W6_QUERY_RESULT         2u
#define W6_QUERY_FLUSHED        10u

/* W6_VINT_REASON */
#define W6_INT_INIT             (1u << 0)
#define W6_INT_WAKEUP           (1u << 1)
#define W6_INT_SLEEP            (1u << 2)
#define W6_INT_CREATE           (1u << 3)
#define W6_INT_FLUSH            (1u << 4)
#define W6_INT_DESTROY          (1u << 5)
#define W6_INT_INIT_SEQ         (1u << 6)
#define W6_INT_SET_FB           (1u << 7)
#define W6_INT_PICTURE          (1u << 8)
#define W6_INT_ENC_SET_PARAM    (1u << 9)
#define W6_INT_SET_DISP         (1u << 10)
#define W6_INT_STREAM           (1u << 15)      /* the stream buffer ran empty (decoder) or full (encoder) */
#define W6_INT_SLEEP_DONE       (1u << 28)
#define W6_INT_SLEEP_IDLE       (1u << 29)

/* W6_INSTANCE's codec. AV1 and VP9 have registers of their own in [G]'s map; their numbers here are in neither driver. */
#define W6_STD_HEVC_DEC         0u
#define W6_STD_HEVC_ENC         1u
#define W6_STD_H264_DEC         2u
#define W6_STD_H264_ENC         3u

/* ---- W6_QUERY_INFO's answer ---- */
#define W6_INFO_FW_VERSION      0x300u
#define W6_INFO_PRODUCT         0x304u          /* four letters, the first in the top byte */
#define W6_INFO_VERSION         0x308u          /* the core's number, 0x6xxx */
#define W6_INFO_STD0            0x30cu
#define W6_INFO_STD1            0x310u
#define W6_INFO_FEATURE         0x314u
#define W6_INFO_DATE            0x318u
#define W6_INFO_REVISION        0x31cu
#define W6_INFO_TYPE            0x320u
#define W6_STD1_HEVC_ENC        (1u << 0)
#define W6_STD1_H264_ENC        (1u << 1)
#define W6_STD1_HEVC_DEC        (1u << 2)
#define W6_STD1_H264_DEC        (1u << 3)
#define W6_FEATURE_HEVC10_ENC   (1u << 3)
#define W6_FEATURE_H264_10_ENC  (1u << 11)

/* ---- CREATE ---- */
#define W6_CREATE_WORK          0x300u
#define W6_CREATE_WORK_BYTES    0x304u
#define W6_CREATE_STREAM        0x308u
#define W6_CREATE_STREAM_BYTES  0x30cu
#define W6_CREATE_STREAM_PARAM  0x310u          /* the stream's byte order, inverted: 15 is little-endian */
#define W6_CREATE_SOURCE_OPTION 0x314u          /* encoder */
#define W6_CREATE_ADDR_EXT      0x318u          /* bits 39:32 of every address of this instance */
#define W6_CREATE_DISPLAY_MODE  0x31cu          /* decoder: 0 display order, 1 decode order */
#define W6_CREATE_CORES         0x330u
#define W6_CREATE_PRIORITY      0x334u          /* bit 8 is a protected instance: never set here */
#define W6_CREATE_TEMP          0x348u
#define W6_CREATE_TEMP_BYTES    0x34cu
#define W6_CREATE_AR_TABLE      0x358u          /* encoder */

#define W6_STREAM_LITTLE        0xfu
#define W6_CORES_ONE            (1u << 8 | 1u << 4 | 1u)        /* one command queued, one core */

/* ---- INIT_SEQ and the decoder's PICTURE: where the stream is ---- */
#define W6_DEC_READ             0x300u
#define W6_DEC_WRITE            0x304u
#define W6_DEC_STREAM_OPTION    0x308u
#define W6_DEC_SRAM             0x30cu          /* PICTURE only, as all below */
#define W6_DEC_WATCH            0x310u          /* what counts as a changed sequence */
#define W6_DEC_USER_DATA        0x314u
#define W6_DEC_LAYERS           0x318u
#define W6_DEC_STAMP            0x32cu

#define W6_STREAM_PICTURE_END   1u              /* the bytes end with the access unit */
#define W6_STREAM_LAST          3u              /* ... and the stream with them */
#define W6_DEC_SRAM_BOTH        3u
#define W6_DEC_LAYERS_ALL       0u              /* every spatial layer, every temporal one */
/* bits: profile, size, crop, depth, pictures kept. Bit 23, the colour, is not asked for: it needs no other buffers */
#define W6_WATCH_HEVC           (1u << 5 | 1u << 16 | 1u << 17 | 1u << 18 | 1u << 19)
#define W6_WATCH_H264           (1u << 16 | 1u << 17 | 1u << 18 | 1u << 19)

/* ---- SET_FB: the block's own compressed reference pictures ---- */
#define W6_FB_INFO              0x300u
#define W6_FB_SIZE              0x304u
#define W6_FB_NUM               0x308u
#define W6_FB_STRIDE            0x30cu          /* encoder */
#define W6_FB_LUMA              0x310u          /* + 24 for each picture, as the five after it */
#define W6_FB_CHROMA            0x314u
#define W6_FB_LUMA_TABLE        0x318u
#define W6_FB_CHROMA_TABLE      0x31cu
#define W6_FB_MOTION            0x320u
#define W6_FB_SMALL             0x324u          /* encoder: the quarter-size picture */
#define W6_FB_STEP              24u
#define W6_FB_DEFAULT_CDF       0x494u
#define W6_FB_SEGMENT_MAP       0x498u
#define W6_FB_MOTION_AHEAD      0x4dcu
#define W6_FB_CR                0x4f0u          /* + 8 for each picture, as the next */
#define W6_FB_CR_TABLE          0x4f4u
#define W6_FB_CR_STEP           8u
#define W6_FB_CR_NONE           0xffffffffu     /* the two chroma planes are kept as one */
#define W6_FB_MAX               31u

#define W6_FB_OPTION_ONLY       (1u << 4)       /* bit 4 set on every call [N] makes */
#define W6_FB_OPTION_FIRST      (1u << 3)
#define W6_FB_OPTION_NONREF     (1u << 26)      /* pictures nothing leans on are kept compressed too */

/* ---- DEC_SET_DISP: a frame of the client's ---- */
#define W6_DISP_FORMAT          0x300u
#define W6_DISP_SIZE            0x304u
#define W6_DISP_INFO            0x308u
#define W6_DISP_Y               0x310u          /* [N] has these three four bytes lower */
#define W6_DISP_CB              0x314u
#define W6_DISP_CR              0x318u
#define W6_DISP_PVRIC           0x49cu          /* the GPU's own compression: 0, plain rows */

/* two planes of 4:2:0, U before V, and the row's bytes in bits 15:0 */
#define W6_DISP_TWO_PLANES      (1u << 28 | 1u << 24 | 1u << 23 | 1u << 16)
#define W6_DISP_16BIT           (1u << 20)      /* ten bits at the top of 16: P010 */

/* ---- the decoder's result (W6_QUERY_RESULT) ---- */
#define W6_RD_READ              0x30cu
#define W6_RD_SEQUENCE          0x310u
#define W6_RD_SAMPLES           0x314u
#define W6_RD_FBC_COUNT         0x328u
#define W6_RD_REORDER           0x32cu
#define W6_RD_NOTE              0x334u
#define W6_RD_SIZE              0x33cu
#define W6_RD_CROP_V            0x340u
#define W6_RD_CROP_H            0x344u
#define W6_RD_TYPE              0x350u
#define W6_RD_DECODED_AT        0x360u
#define W6_RD_SHOWN_AT          0x364u
#define W6_RD_DAMAGE            0x370u          /* blocks in error << 16 | blocks */
#define W6_RD_SHOWN             0x3a8u
#define W6_RD_RELEASED          0x3acu          /* how many; [N] has a bit mask here */
#define W6_RD_END               0x3c0u
#define W6_RD_DECODED           0x3c4u
#define W6_RD_WARNING           0x3ccu
#define W6_RD_ERROR             0x3d0u
#define W6_RD_SUCCESS           0x3d4u
#define W6_RD_MOTION_COUNT      0x3e4u
#define W6_RD_RELEASED_AT       0x3e8u          /* + 4 for each */

#define W6_NOTE_CHANGED         (1u << 0)
#define W6_NOTE_NO_FRAME        (1u << 1)

/* ---- ENC_SET_PARAM ---- */
#define W6_EP_ENABLE            0x300u
#define W6_EP_SIZE              0x304u
#define W6_EP_MAP_ENDIAN        0x308u
#define W6_EP_SPS               0x30cu
#define W6_EP_PPS               0x310u
#define W6_EP_GOP               0x314u
#define W6_EP_INTRA             0x318u
#define W6_EP_CROP_V            0x31cu
#define W6_EP_CROP_H            0x320u
#define W6_EP_RDO               0x324u
#define W6_EP_SLICE             0x328u
#define W6_EP_REFRESH           0x32cu
#define W6_EP_INTRA_QP          0x330u
#define W6_EP_FRAME_RATE        0x334u
#define W6_EP_BIT_RATE          0x338u
#define W6_EP_RATE              0x33cu
#define W6_EP_HVS               0x340u
#define W6_EP_MAX_BIT_RATE      0x344u
#define W6_EP_BUFFER_MS         0x348u
#define W6_EP_INTER_QP          0x34cu
#define W6_EP_TURN              0x350u
#define W6_EP_TICK              0x354u
#define W6_EP_TIME_SCALE        0x358u
#define W6_EP_TICKS_PER_PICTURE 0x35cu
#define W6_EP_MAX_INTRA_BITS    0x360u
#define W6_EP_MAX_INTER_BITS    0x364u
#define W6_EP_BACKGROUND        0x36cu
#define W6_EP_NON_VCL           0x370u
#define W6_EP_VUI               0x374u
#define W6_EP_HRD               0x378u
#define W6_EP_ROUNDING          0x380u
#define W6_EP_QUANT1            0x384u
#define W6_EP_QUANT2            0x388u
#define W6_EP_CUSTOM_GOP        0x38cu
#define W6_EP_TILE              0x3d0u
#define W6_EP_COLOUR            0x4f8u

#define W6_EP_OPTION_ALL        0u
#define W6_EP_OPTION_CHANGE     1u
#define W6_EP_CHANGE_BIT_RATE   (1u << 10)

/* ---- the encoder's PICTURE ---- */
#define W6_EN_STREAM            0x300u
#define W6_EN_STREAM_BYTES      0x304u
#define W6_EN_STREAM_OPTION     0x308u
#define W6_EN_SRAM              0x30cu
#define W6_EN_REPORT            0x310u
#define W6_EN_MOTION0           0x318u
#define W6_EN_MOTION1           0x31cu
#define W6_EN_MAP               0x320u
#define W6_EN_MAP_AT            0x324u
#define W6_EN_SOURCE_INDEX      0x32cu
#define W6_EN_SOURCE_Y          0x330u
#define W6_EN_SOURCE_U          0x334u
#define W6_EN_SOURCE_V          0x338u
#define W6_EN_SOURCE_STRIDE     0x33cu
#define W6_EN_SOURCE_FORMAT     0x340u
#define W6_EN_SOURCE_BUS        0x348u
#define W6_EN_CODE              0x34cu
#define W6_EN_PICTURE           0x350u
#define W6_EN_LONG_TERM         0x354u
#define W6_EN_SEI0              0x358u          /* four of them, 4 apart */
#define W6_EN_STAMP             0x3f8u

#define W6_EN_NO_SOURCE         0xffffffffu
#define W6_EN_STREAM_LINES      (1u << 6)       /* the stream is written out through the block's line buffer */
#define W6_EN_SRAM_BOTH         3u
#define W6_EN_CODE_PICTURE      3u              /* the picture, and the headers where they are due */
#define W6_EN_SOURCE_420        (1u << 28 | 0xfu << 12 | 1u << 1)      /* two planes, U first, little-endian */
#define W6_EN_SOURCE_10BIT      (1u << 4)       /* at the top of 16 bits */
#define W6_EN_FORCE_SYNC        (3u << 21 | 1u << 20)
#define W6_EN_INTRA_ALL         (3u << 28)

/* ---- the encoder's result ---- */
#define W6_RE_READ              0x300u
#define W6_RE_WRITE             0x304u
#define W6_RE_FBC_COUNT         0x308u
#define W6_RE_SOURCES           0x30cu
#define W6_RE_TYPE              0x310u
#define W6_RE_INDEX             0x318u
#define W6_RE_SKIPPED           0x320u
#define W6_RE_QP                0x334u
#define W6_RE_BYTES             0x338u
#define W6_RE_SOURCE            0x340u
#define W6_RE_NAL               0x348u
#define W6_RE_WARNING           0x3acu
#define W6_RE_ERROR             0x3b0u
#define W6_RE_SUCCESS           0x3b4u
#define W6_RE_MOTION_COUNT      0x404u

/* W6_RE_INDEX when it is not a picture's */
#define W6_RE_INDEX_END         0xffffffffu
#define W6_RE_INDEX_DELAY       0xfffffffeu
#define W6_RE_INDEX_HEADER      0xfffffffdu
#define W6_RE_INDEX_CHANGED     0xfffffffcu
#define W6_TYPE_IDR             5u

/* ---- W6_RET_FAIL_REASON, and the high bits of W6_RD_ERROR and W6_RE_ERROR ---- */
#define W6_WHY_QUEUE            0x00000001u
#define W6_WHY_NO_ACCESS        0x00000004u
#define W6_WHY_PRIVILEGE        0x00000008u
#define W6_WHY_DATA_ACCESS      0x00000020u
#define W6_WHY_BUS              0x00000200u
#define W6_WHY_NOT_READY        0x00000800u
#define W6_WHY_RUNNING          0x00001000u
#define W6_WHY_COMMAND          0x00002000u
#define W6_WHY_CODEC            0x00004000u
#define W6_WHY_QUERY            0x00008000u
#define W6_WHY_WATCHDOG         0x00020000u
#define W6_WHY_NOT_SUPPORTED    0x00100000u
#define W6_WHY_MEMORY           0x00200000u
#define W6_WHY_PROFILE          0x00400000u
#define W6_WHY_TIMEOUT          0x40000000u

#endif /* HAKIOS_WAVE6_REGS_H */
