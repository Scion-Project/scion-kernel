// SPDX-License-Identifier: MIT-0
/*
 * drivers/media/lga/hakios.lga_vpu_ta.h: what this kernel may say to the codec's service inside Trusty, as bytes. Plain C,
 * no kernel headers (tools/lga_vpu_fw_test.c).
 *
 *   lga_vpu_ta_protect()     request 1: here is the firmware. The service takes the memory away from the normal world,
 *                            checks the firmware's signature, and sets up the secure side of the codec's SMMU
 *   lga_vpu_ta_unprotect()   request 2: undo the first and the third
 *   lga_vpu_ta_wrong()       the allow-list, asked of the finished bytes just before they leave: these two requests, about
 *                            this one piece of memory, and nothing else
 *   lga_vpu_ta_answer()      an answer taken apart
 *
 * The memory is the phone's fixed firmware memory (hakios.lga_vpu_hw.h). Its address and size are not arguments of
 * anything here. Neither request starts the codec's processor. Nothing here is about protected content: no other request
 * number, no buffer of a client.
 *
 * Source, facts only: Google's codec3p driver (GPL-2.0; codec3p_secure.h, vpu_secure.c): the port, the two requests'
 * layout, the answer, the ten seconds. The service itself is not public. This has not run on a phone.
 */
#ifndef HAKIOS_LGA_VPU_TA_H
#define HAKIOS_LGA_VPU_TA_H

#include <stddef.h>
#include <stdint.h>
#include "hakios.lga_vpu_hw.h"

#define LGA_VPU_TA_PORT         "com.android.trusty.pixel.codec3p"
#define LGA_VPU_TA_PROTECT      1u
#define LGA_VPU_TA_UNPROTECT    2u
#define LGA_VPU_TA_VERSION      0u              /* the second word of each request */
#define LGA_VPU_TA_PROTECT_LEN  24u             /* command, version, address (8 bytes), size, the file's size */
#define LGA_VPU_TA_UNPROTECT_LEN 8u             /* command, version */
#define LGA_VPU_TA_ANSWER_LEN   8u              /* the command, a result: 0 for done */
#define LGA_VPU_TA_ANSWER_MS    10000u

static inline void
lga_vpu_ta_put32(uint8_t *p, uint32_t v)
{
	for (unsigned i = 0; i < 4; i++) {
		p[i] = (uint8_t)(v >> (8 * i));
	}
}

static inline uint32_t
lga_vpu_ta_get32(const uint8_t *p)
{
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* both: the request's length */
static inline uint32_t
lga_vpu_ta_protect(uint8_t req[LGA_VPU_TA_PROTECT_LEN], uint32_t file_size)
{
	lga_vpu_ta_put32(req, LGA_VPU_TA_PROTECT);
	lga_vpu_ta_put32(req + 4, LGA_VPU_TA_VERSION);
	lga_vpu_ta_put32(req + 8, (uint32_t)LGA_VPU_FW_PA);
	lga_vpu_ta_put32(req + 12, (uint32_t)(LGA_VPU_FW_PA >> 32));
	lga_vpu_ta_put32(req + 16, LGA_VPU_FW_RESERVED);
	lga_vpu_ta_put32(req + 20, file_size);
	return LGA_VPU_TA_PROTECT_LEN;
}

static inline uint32_t
lga_vpu_ta_unprotect(uint8_t req[LGA_VPU_TA_UNPROTECT_LEN])
{
	lga_vpu_ta_put32(req, LGA_VPU_TA_UNPROTECT);
	lga_vpu_ta_put32(req + 4, LGA_VPU_TA_VERSION);
	return LGA_VPU_TA_UNPROTECT_LEN;
}

/* NULL if these bytes may leave, else why not. It reads what is about to be sent and trusts nothing that made it. */
static inline const char *
lga_vpu_ta_wrong(const uint8_t *req, uint32_t len)
{
	if (len != LGA_VPU_TA_PROTECT_LEN && len != LGA_VPU_TA_UNPROTECT_LEN) {
		return "a request of a length neither of the two has";
	}
	if (lga_vpu_ta_get32(req) != (len == LGA_VPU_TA_PROTECT_LEN ? LGA_VPU_TA_PROTECT : LGA_VPU_TA_UNPROTECT)) {
		return "a request that is not on the list";
	}
	if (lga_vpu_ta_get32(req + 4) != LGA_VPU_TA_VERSION) {
		return "a request of another version";
	}
	if (len == LGA_VPU_TA_PROTECT_LEN) {
		if (lga_vpu_ta_get32(req + 8) != (uint32_t)LGA_VPU_FW_PA || lga_vpu_ta_get32(req + 12) != (uint32_t)(LGA_VPU_FW_PA >> 32) ||
		    lga_vpu_ta_get32(req + 16) != LGA_VPU_FW_RESERVED) {
			return "a request about memory that is not the firmware's";
		}
		if (lga_vpu_ta_get32(req + 20) == 0 || lga_vpu_ta_get32(req + 20) > LGA_VPU_FW_MAX) {
			return "a request with a file size no firmware has";
		}
	}
	return NULL;
}

/* NULL if it is the answer to that command, with the service's result; else what is wrong with it */
static inline const char *
lga_vpu_ta_answer(uint32_t command, const uint8_t *rsp, uint32_t len, uint32_t *result)
{
	if (len != LGA_VPU_TA_ANSWER_LEN) {
		return "the codec's service answered with a message of another length";
	}
	if (lga_vpu_ta_get32(rsp) != command) {
		return "the codec's service answered another command";
	}
	*result = lga_vpu_ta_get32(rsp + 4);
	return NULL;
}

#endif /* HAKIOS_LGA_VPU_TA_H */
