// SPDX-License-Identifier: MIT-0
/*
 * drivers/media/lga/hakios.lga_vpu_fw.h: the codec's firmware handed to the secure side and taken back: the order, and what
 * may no longer happen after which answer. Plain C over a few callbacks, so that tools/lga_vpu_fw_test.c runs it against a
 * model of the memory and the service on a computer (tools/lga-vpu-fw-test.sh); the kernel's side of the callbacks is
 * hakios.lga_vpu_service.c.
 *
 *   lga_vpu_fw_hand_over()   one whole go:
 *     1  the file, the boot loader's device tree and this kernel's own memory are checked. Nothing is touched yet
 *     2  the codec is powered, its status registers read, found idle and never started, and powered OFF (lga_vpu_look())
 *     3  the service is asked for a channel
 *     4  the file is copied to the start of its memory, the caches are written back, the mapping is taken away
 *     5  request 1: the service takes the memory, and says whether it accepts the firmware
 *     6  request 2: the memory comes back
 *
 * The codec's processor is never started here, and the codec has no power from step 2's end on. That is the order of
 * Google's driver too: it sends both requests while the codec is off.
 *
 * Who the memory belongs to (enum lga_vpu_mem) decides what is still allowed:
 *   OURS    may be written, and request 1 sent
 *   GIVEN   request 1 was accepted in this boot: it is not touched, and request 2 may be sent
 *   GONE    a request was refused, not answered, or answered with something unknown: whoever has it now, it is not
 *           touched again and nothing more is sent until the phone restarts. An access to memory the secure side has taken
 *           is an error the kernel dies of
 *
 * Sources: hakios.lga_vpu_ta.h. This has not run on a phone.
 */
#ifndef HAKIOS_LGA_VPU_FW_H
#define HAKIOS_LGA_VPU_FW_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "hakios.lga_vpu_hw.h"
#include "hakios.lga_vpu_seq.h"
#include "hakios.lga_vpu_ta.h"
#include "hakios.lga_vpu_tree.h"
#include "hakios.wave6_mem.h"

#define LGA_VPU_PAGE            4096u

enum lga_vpu_mem { LGA_VPU_MEM_OURS, LGA_VPU_MEM_GIVEN, LGA_VPU_MEM_GONE };

struct lga_vpu_fw_hw {
	const struct lga_vpu_hw *block;                         /* the codec: its power, its registers */
	bool (*kernels)(void *ctx, uint64_t pa);                /* this page is memory this kernel gives out */
	const char *(*open)(void *ctx);                         /* a channel to LGA_VPU_TA_PORT */
	const char *(*map)(void *ctx);                          /* the firmware's memory, all of it, mapped */
	void (*wr32)(void *ctx, uint32_t off, uint32_t v);      /* ... written */
	void (*clean)(void *ctx);                               /* ... no line of it left in a cache */
	void (*unmap)(void *ctx);
	const char *(*send)(void *ctx, const uint8_t *req, uint32_t len);
	const char *(*recv)(void *ctx, uint8_t *rsp, uint32_t cap, uint32_t *len, uint32_t ms);
	void *ctx;
};

struct lga_vpu_fw {
	enum lga_vpu_mem mem;                   /* zeroed at boot: OURS */
	bool off;                               /* the codec was found never started, and its power taken away */
	bool accepted;                          /* the service took the firmware */
	uint32_t answers;                       /* how many came, and the last one's words, for the log */
	uint32_t answer_len, answer[2];
	struct lga_vpu_state look;
};

/* One request and its answer; NULL for "done". Whatever else comes of it, the memory is GONE. */
static inline const char *
lga_vpu_fw_ask(struct lga_vpu_fw *fw, const struct lga_vpu_fw_hw *hw, uint32_t command, uint32_t file_size)
{
	uint8_t req[LGA_VPU_TA_PROTECT_LEN] = { 0 }, rsp[LGA_VPU_TA_ANSWER_LEN] = { 0 };
	uint32_t len = 0, got = 0, result = ~0u;
	enum lga_vpu_mem then = LGA_VPU_MEM_GONE;
	const char *why;

	if (command == LGA_VPU_TA_PROTECT && fw->mem == LGA_VPU_MEM_OURS) {
		len = lga_vpu_ta_protect(req, file_size);
		then = LGA_VPU_MEM_GIVEN;
	} else if (command == LGA_VPU_TA_UNPROTECT && fw->mem == LGA_VPU_MEM_GIVEN) {
		len = lga_vpu_ta_unprotect(req);
		then = LGA_VPU_MEM_OURS;
	} else {
		return "not a request for this moment: nothing sent";
	}
	if (!fw->off) {
		return "the codec may be running: nothing sent";
	}
	fw->mem = LGA_VPU_MEM_GONE;             /* until the answer says otherwise */
	if ((why = lga_vpu_ta_wrong(req, len)) != NULL || (why = hw->send(hw->ctx, req, len)) != NULL ||
	    (why = hw->recv(hw->ctx, rsp, sizeof(rsp), &got, LGA_VPU_TA_ANSWER_MS)) != NULL) {
		return why;
	}
	fw->answers++;
	fw->answer_len = got;
	fw->answer[0] = lga_vpu_ta_get32(rsp);
	fw->answer[1] = lga_vpu_ta_get32(rsp + 4);
	if ((why = lga_vpu_ta_answer(command, rsp, got, &result)) != NULL) {
		return why;
	}
	if (result != 0) {
		return command == LGA_VPU_TA_PROTECT ? "the codec's service refuses the firmware" : "the codec's service keeps the memory";
	}
	fw->mem = then;
	return NULL;
}

/* the file to the start of the memory, zeros after it; then nothing of it in a cache, and no mapping of it */
static inline const char *
lga_vpu_fw_place(const struct lga_vpu_fw *fw, const struct lga_vpu_fw_hw *hw, const uint8_t *file, uint32_t size)
{
	const char *why;

	if (fw->mem != LGA_VPU_MEM_OURS) {
		return "the firmware's memory is not ours: not touched";
	}
	if ((why = hw->map(hw->ctx)) != NULL) {
		return why;
	}
	hw->clean(hw->ctx);             /* what the boot loader left of it in a cache is not to land on the copy */
	for (uint32_t off = 0; off < LGA_VPU_FW_RESERVED; off += 4) {
		uint32_t v = 0;

		for (uint32_t i = 0; i < 4 && off + i < size; i++) {
			v |= (uint32_t)file[off + i] << (8 * i);
		}
		hw->wr32(hw->ctx, off, v);
	}
	hw->clean(hw->ctx);
	hw->unmap(hw->ctx);
	return NULL;
}

/* step 1: what has to be right before anything is touched */
static inline const char *
lga_vpu_fw_wrong(const struct lga_vpu_fw_hw *hw, const uint8_t *file, size_t size, const uint8_t *tree, size_t tree_size)
{
	const char *why = wave6_firmware_wrong(file, size, LGA_VPU_FW_MAX);

	if (why == NULL) {
		why = lga_vpu_tree_wrong(tree, tree_size);
	}
	for (uint32_t off = 0; why == NULL && off < LGA_VPU_FW_RESERVED; off += LGA_VPU_PAGE) {
		if (hw->kernels(hw->ctx, LGA_VPU_FW_PA + off)) {
			why = "the firmware's memory is in use by this kernel";
		}
	}
	return why;
}

/* NULL: the service took the firmware and gave the memory back. Else why not; fw says how far it got and who has the memory */
static inline const char *
lga_vpu_fw_hand_over(struct lga_vpu_fw *fw, const struct lga_vpu_fw_hw *hw, const uint8_t *file, size_t size,
    const uint8_t *tree, size_t tree_size)
{
	const char *why;

	fw->off = false;
	fw->accepted = false;
	if (fw->mem != LGA_VPU_MEM_OURS) {
		return "the firmware's memory is not ours any more in this boot";
	}
	if ((why = lga_vpu_fw_wrong(hw, file, size, tree, tree_size)) != NULL) {
		return why;
	}
	if ((why = lga_vpu_look(hw->block, &fw->look)) != NULL) {
		return why;
	}
	if (!lga_vpu_untouched(&fw->look)) {
		return lga_vpu_verdict(&fw->look);
	}
	fw->off = true;
	if ((why = hw->open(hw->ctx)) != NULL || (why = lga_vpu_fw_place(fw, hw, file, (uint32_t)size)) != NULL ||
	    (why = lga_vpu_fw_ask(fw, hw, LGA_VPU_TA_PROTECT, (uint32_t)size)) != NULL) {
		return why;
	}
	fw->accepted = true;
	return lga_vpu_fw_ask(fw, hw, LGA_VPU_TA_UNPROTECT, 0);
}

#endif /* HAKIOS_LGA_VPU_FW_H */
