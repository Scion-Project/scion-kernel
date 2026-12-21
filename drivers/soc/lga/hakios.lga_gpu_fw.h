/*
 * The Pixel 10's GPU firmware on its way to the service that starts it, in plain C with no kernel headers
 * (tools/lga_gpu_fw_test.c runs it on a computer against a made-up image, tools/lga-gpu-fw-test.sh). The image is the
 * phone's own file, rgx.fw.71.2.2448.1212 from its vendor partition: it is never part of this kernel or its
 * repository, and nothing here can make one.
 *
 *   lga_gpu_fw_check()    is this file the firmware everything here was worked out for: its length, its header and
 *                         footer marks, the core it is for, its version, and the sizes of its five sections. Nothing
 *                         is placed or sent for a file that is not
 *   lga_gpu_fw_place()    the GPU's private memory (2 MiB at the start of its reserved range) cleared, and the image
 *                         written where the service expects its two parts
 *   lga_gpu_fw_request()  the message that tells the service where everything is and where each section goes
 *
 * The service checks the image's signature itself and builds the sections from it; this side only puts the signed
 * bytes down and says where. The private memory is written and never read: the service may close it to this side
 * once it has the message. A second hand-over in one boot is refused by the service, so there is one.
 *
 * Sources: the Pixel 10 Pro port's GPU client (Anders Madsen, blazer_gpu_tipc.c, MIT; see NOTICE), whose hand-over
 * the service accepted on a Pixel 10 Pro; the reserved range is the stock device tree's gpu_fw@b9f00000. Not yet run
 * by this kernel on a phone.
 */
#ifndef _HAKIOS_LGA_GPU_FW_H_
#define _HAKIOS_LGA_GPU_FW_H_

#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "hakios.lga_gpu_ta.h"

#define LGA_GPU_FW_NAME         "rgx.fw.71.2.2448.1212"
#define LGA_GPU_FW_MAX          0x100000u       /* for whoever reads the file: none longer is the firmware */

/* the GPU's reserved memory and what is where in its first, private part */
#define LGA_GPU_FW_PA           0xb9f00000ULL
#define LGA_GPU_FW_PRIVATE      0x200000u
#define LGA_GPU_FW_OFF_CODE     0x0u
#define LGA_GPU_FW_OFF_CCODE    0x30000u        /* "core memory" code */
#define LGA_GPU_FW_OFF_BODY     0x3c000u        /* the image without its header */
#define LGA_GPU_FW_OFF_HDR      0x90000u        /* the image's header */
#define LGA_GPU_FW_OFF_DATA     0x130000u
#define LGA_GPU_FW_OFF_CDATA    0x13c000u
#define LGA_GPU_FW_OFF_RODATA   0x1e0000u
#define LGA_GPU_FW_HEAP_VA      0xc0000000u     /* where the firmware sees the start of this memory */

/* the image: a length word, a 4 KiB header, the body; the body's last 4 KiB describe it */
#define LGA_GPU_FW_HDR_SIZE     0x1000u
#define LGA_GPU_FW_HDR_VERSION  1u
#define LGA_GPU_FW_HDR_MAGIC_AT 0x864u
#define LGA_GPU_FW_HDR_MAGIC    0x46555047u     /* "GPUF" */
#define LGA_GPU_FW_INFO_BACK    0x1000u         /* the description, from the end */
#define LGA_GPU_FW_FOOT_BACK    0x800u          /* the footer, from the end */
#define LGA_GPU_FW_FOOT_MAGIC   0x1badd00du
#define LGA_GPU_FW_ABI          41u
#define LGA_GPU_FW_BVNC_LOW     0x099004bcu     /* 71.2.2448.1212 */
#define LGA_GPU_FW_BVNC_HIGH    0x00470002u
#define LGA_GPU_FW_MAJOR        26u
#define LGA_GPU_FW_MINOR        1u
#define LGA_GPU_FW_INFO_VERSION 3u
#define LGA_GPU_FW_INFO_MIN     0x30u
#define LGA_GPU_FW_ENTRY        24u             /* a section's entry: its type at +4, its size at +16 */
#define LGA_GPU_FW_ENTRIES      8u

enum lga_gpu_fw_section {
	LGA_GPU_FW_CODE = 1,
	LGA_GPU_FW_DATA = 2,
	LGA_GPU_FW_RODATA = 3,
	LGA_GPU_FW_CCODE = 4,
	LGA_GPU_FW_CDATA = 5,
	LGA_GPU_FW_SECTIONS = 6,
};

/* the sections' sizes in the image everything here was worked out for, by type */
static const uint32_t lga_gpu_fw_sizes[LGA_GPU_FW_SECTIONS] = {
	[LGA_GPU_FW_CODE] = 0x30000, [LGA_GPU_FW_DATA] = 0xa000, [LGA_GPU_FW_RODATA] = 0x3000,
	[LGA_GPU_FW_CCODE] = 0xc000, [LGA_GPU_FW_CDATA] = 0x4840,
};

/* the hand-over message */
#define LGA_GPU_TA_SEND         1u
#define LGA_GPU_TA_SEND_VERSION 1u
#define LGA_GPU_TA_SEND_LEN     512u
#define LGA_GPU_TA_SEND_MS      30000u
#define LGA_GPU_TA_VIA_TF_A     1u              /* the core is started through an SMC, by this side, later */
#define LGA_GPU_TA_PAGE_SHIFT   12u

struct lga_gpu_fw {
	const uint8_t *hdr, *body;
	uint32_t hdr_size, body_size;
};

static inline uint16_t
lga_gpu_fw_g16(const uint8_t *p)
{
	return (uint16_t)(p[0] | p[1] << 8);
}

static inline void
lga_gpu_fw_p32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
	p[2] = (uint8_t)(v >> 16);
	p[3] = (uint8_t)(v >> 24);
}

/* NULL and *fw for the firmware this was worked out for; else what about the file is not right. */
static inline const char *
lga_gpu_fw_check(const uint8_t *file, uint32_t len, struct lga_gpu_fw *fw)
{
	uint32_t sizes[LGA_GPU_FW_SECTIONS] = { 0 };
	uint32_t image, head, n;
	const uint8_t *img, *info, *foot;

	if (len < 4) {
		return "the firmware file's length cannot be";
	}
	image = lga_gpu_ta_g32(file);
	if (image != len - 4 || (image & 3) != 0 || image < LGA_GPU_FW_HDR_SIZE + LGA_GPU_FW_INFO_BACK) {
		return "the firmware file's length word does not agree with the file";
	}
	img = file + 4;
	if (lga_gpu_ta_g32(img) != LGA_GPU_FW_HDR_VERSION || lga_gpu_ta_g32(img + LGA_GPU_FW_HDR_MAGIC_AT) != LGA_GPU_FW_HDR_MAGIC) {
		return "the firmware file has no image header";
	}
	foot = img + image - LGA_GPU_FW_FOOT_BACK;
	if (lga_gpu_ta_g32(foot) != LGA_GPU_FW_ABI || lga_gpu_ta_g32(foot + 4) != LGA_GPU_FW_FOOT_MAGIC) {
		return "the firmware is of another interface version";
	}
	info = img + image - LGA_GPU_FW_INFO_BACK;
	head = lga_gpu_ta_g32(info + 4);
	n = lga_gpu_ta_g32(info + 8);
	if (lga_gpu_ta_g32(info) != LGA_GPU_FW_INFO_VERSION || head < LGA_GPU_FW_INFO_MIN || head > LGA_GPU_FW_INFO_BACK ||
	    lga_gpu_ta_g32(info + 12) != LGA_GPU_FW_ENTRY || n > LGA_GPU_FW_ENTRIES ||
	    head + n * LGA_GPU_FW_ENTRY > LGA_GPU_FW_INFO_BACK) {
		return "the firmware's description of itself is not the kind this reads";
	}
	if (lga_gpu_ta_g32(info + 16) != LGA_GPU_FW_BVNC_LOW || lga_gpu_ta_g32(info + 20) != LGA_GPU_FW_BVNC_HIGH) {
		return "the firmware is for another GPU core";
	}
	if (lga_gpu_fw_g16(info + 32) != LGA_GPU_FW_MAJOR || lga_gpu_fw_g16(info + 34) != LGA_GPU_FW_MINOR) {
		return "the firmware is of another version";
	}
	for (uint32_t i = 0; i < n; i++) {
		const uint8_t *e = info + head + i * LGA_GPU_FW_ENTRY;
		const uint32_t type = lga_gpu_ta_g32(e + 4), size = lga_gpu_ta_g32(e + 16);

		if (type == 0 || type >= LGA_GPU_FW_SECTIONS || size > LGA_GPU_FW_PRIVATE) {
			return "the firmware has a section of a kind this does not know";
		}
		sizes[type] += size;
	}
	for (unsigned t = LGA_GPU_FW_CODE; t < LGA_GPU_FW_SECTIONS; t++) {
		if (sizes[t] != lga_gpu_fw_sizes[t]) {
			return "the firmware's sections are not the sizes its memory was laid out for";
		}
	}
	fw->hdr = img;
	fw->hdr_size = LGA_GPU_FW_HDR_SIZE;
	fw->body = img + LGA_GPU_FW_HDR_SIZE;
	fw->body_size = image - LGA_GPU_FW_HDR_SIZE;
	if (fw->body_size > LGA_GPU_FW_OFF_HDR - LGA_GPU_FW_OFF_BODY) {
		return "the firmware's body does not fit where it goes";
	}
	return NULL;
}

/* Words written at offsets into the private memory, in rising order within each part; nothing is read. */
static inline void
lga_gpu_fw_place(const struct lga_gpu_fw *fw, void (*wr32)(void *ctx, uint32_t off, uint32_t v), void *ctx)
{
	const struct { uint32_t at; const uint8_t *from; uint32_t len; } part[2] = {
		{ LGA_GPU_FW_OFF_BODY, fw->body, fw->body_size },
		{ LGA_GPU_FW_OFF_HDR, fw->hdr, fw->hdr_size },
	};

	for (uint32_t off = 0; off < LGA_GPU_FW_PRIVATE; off += 4) {
		wr32(ctx, off, 0);
	}
	for (unsigned p = 0; p < 2; p++) {
		for (uint32_t i = 0; i < part[p].len; i += 4) {
			uint8_t w[4] = { 0, 0, 0, 0 };

			memcpy(w, part[p].from + i, part[p].len - i < 4 ? part[p].len - i : 4);
			wr32(ctx, part[p].at + i, lga_gpu_ta_g32(w));
		}
	}
}

/* One piece of memory in the message: where it is, where the firmware sees it (0: the service decides), its size. */
static inline void
lga_gpu_fw_mem(uint8_t *m, uint32_t off, uint32_t fw_va, uint32_t size)
{
	const uint64_t pa = LGA_GPU_FW_PA + off;

	lga_gpu_fw_p32(m, (uint32_t)pa);
	lga_gpu_fw_p32(m + 4, (uint32_t)(pa >> 32));
	lga_gpu_fw_p32(m + 8, fw_va);
	lga_gpu_fw_p32(m + 12, size);
}

static inline void
lga_gpu_fw_request(uint8_t req[LGA_GPU_TA_SEND_LEN], const struct lga_gpu_fw *fw)
{
	memset(req, 0, LGA_GPU_TA_SEND_LEN);
	lga_gpu_fw_p32(req, LGA_GPU_TA_SEND);
	lga_gpu_fw_p32(req + 4, LGA_GPU_TA_SEND_VERSION);
	lga_gpu_fw_mem(req + 8, LGA_GPU_FW_OFF_BODY, 0, fw->body_size);
	lga_gpu_fw_mem(req + 24, LGA_GPU_FW_OFF_HDR, 0, fw->hdr_size);
	lga_gpu_fw_mem(req + 40, LGA_GPU_FW_OFF_CODE, 0, lga_gpu_fw_sizes[LGA_GPU_FW_CODE]);
	lga_gpu_fw_mem(req + 56, LGA_GPU_FW_OFF_DATA, 0, lga_gpu_fw_sizes[LGA_GPU_FW_DATA]);
	lga_gpu_fw_mem(req + 72, LGA_GPU_FW_OFF_RODATA, 0, lga_gpu_fw_sizes[LGA_GPU_FW_RODATA]);
	lga_gpu_fw_mem(req + 88, LGA_GPU_FW_OFF_CCODE, LGA_GPU_FW_HEAP_VA + LGA_GPU_FW_OFF_CCODE, lga_gpu_fw_sizes[LGA_GPU_FW_CCODE]);
	lga_gpu_fw_mem(req + 104, LGA_GPU_FW_OFF_CDATA, LGA_GPU_FW_HEAP_VA + LGA_GPU_FW_OFF_CDATA,
	    (lga_gpu_fw_sizes[LGA_GPU_FW_CDATA] + 0xfffu) & ~0xfffu);
	lga_gpu_fw_p32(req + 120, LGA_GPU_TA_VIA_TF_A);
	lga_gpu_fw_p32(req + 124, LGA_GPU_TA_PAGE_SHIFT);
}

#endif
