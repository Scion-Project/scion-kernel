/*
 * The Pixel 10's GPU service inside Trusty, as bytes, in plain C with no kernel headers (tools/lga_gpu_test.c). The
 * GPU's firmware is not this kernel's to start: a service on the secure side is handed the image, checks it, and
 * starts the core. This is the start of speaking to it: its port's name, and the question that changes nothing.
 *
 *   lga_gpu_ta_ping()     the request that asks whether the service is there
 *   lga_gpu_ta_answer()   an answer taken apart: NULL if it is the answer to the command asked, with the service's
 *                         result (0 for done)
 *
 * Every answer of the service starts the same: the command it answers and a result, four bytes each.
 *
 * Sources: the Pixel 10 Pro port's GPU client (Anders Madsen, blazer_gpu_tipc.c, MIT; see NOTICE), whose ping this
 * service answered on a Pixel 10 Pro. Not yet run by this kernel on a phone.
 */
#ifndef _HAKIOS_LGA_GPU_TA_H_
#define _HAKIOS_LGA_GPU_TA_H_

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define LGA_GPU_TA_PORT         "com.android.trusty.pixel_gpu"
#define LGA_GPU_TA_PING         0u              /* the first of the service's commands */
#define LGA_GPU_TA_REQ_LEN      8u              /* a request without arguments: the command and a zero word */
#define LGA_GPU_TA_RSP_LEN      8u              /* an answer without more: the command and the result */
#define LGA_GPU_TA_ANSWER_MS    5000u

static inline uint32_t
lga_gpu_ta_g32(const uint8_t *p)
{
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static inline void
lga_gpu_ta_ping(uint8_t req[LGA_GPU_TA_REQ_LEN])
{
	memset(req, 0, LGA_GPU_TA_REQ_LEN);
	req[0] = LGA_GPU_TA_PING;
}

static inline const char *
lga_gpu_ta_answer(uint32_t command, const uint8_t *rsp, uint32_t len, uint32_t *result)
{
	if (len != LGA_GPU_TA_RSP_LEN) {
		return "the GPU's service answered with a message of another length";
	}
	if (lga_gpu_ta_g32(rsp) != command) {
		return "the GPU's service answered another command";
	}
	*result = lga_gpu_ta_g32(rsp + 4);
	return NULL;
}

#endif
