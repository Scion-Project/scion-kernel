// SPDX-License-Identifier: MIT-0
/*
 * drivers/media/mfc/hakios.mfc_enc_dev.h: /dev/hakios-enc, the Exynos video codec block as an H.264 encoder, between the iOS
 * 27 fork's bsd/dev/hakios.mfc_enc.h and the encoder of the camera's library (tools/ios27/camera/camera_encode.c). One client
 * and one session at a time (EBUSY), and none while a film that is played has the block's memory (EBUSY too): the client then
 * leaves the pictures to software. Annex B comes out. From danstronics' tree (https://github.com/danstronics/ios27-s9plus-exynos,
 * 25 December 2026).
 */
#ifndef HAKIOS_MFC_ENC_DEV_H
#define HAKIOS_MFC_ENC_DEV_H
#include <stdint.h>
#include <sys/ioccom.h>

#define HAKIOS_ENC_DEV          "/dev/hakios-enc"

struct hakios_enc_open {
	uint32_t width, height;         /* even; at most 1920x1088 or upright */
	uint32_t fps, bitrate, gop;     /* gop: pictures between IDR pictures */
	uint32_t profile, level;        /* 0 baseline, 1 main, 2 high; level 31, 40... (0: chosen) */
	uint32_t signal;                /* 0, or 1 << 31 | full range << 25 | 1 << 24 | primaries << 16 | transfer << 8 | matrix */
	uint64_t header;                /* room of 256 bytes: the parameter sets */
	uint32_t header_bytes;          /* out */
	uint32_t pad;
};
struct hakios_enc_frame {
	uint64_t y, uv, out;            /* NV12 in, stream out */
	uint32_t y_stride, uv_stride;
	uint32_t room;                  /* at `out` */
	uint32_t force_idr;
	uint32_t bitrate;               /* 0: as it was */
	uint32_t bytes, type;           /* out: type 1 I (always IDR), 2 P, 0 or 4 nothing */
	uint32_t us_copy, us_block;     /* out: times */
	uint32_t pad;
};
#define HAKIOS_ENC_OPEN         _IOWR('E', 0x30, struct hakios_enc_open)
#define HAKIOS_ENC_FRAME        _IOWR('E', 0x31, struct hakios_enc_frame)
#define HAKIOS_ENC_CLOSE        _IO('E', 0x32)
#endif
