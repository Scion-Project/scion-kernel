// SPDX-License-Identifier: MIT-0
/* tools/wave6/model_enc.c: the encoder of the model firmware (tools/wave6/model.h says what the model is) */
#include "model.h"

#define R(at)   (M.reg[(at) / 4])

static struct {
	uint32_t index, tag, sync;
} queue[16];
static uint32_t nqueue;

static uint32_t
up(uint32_t x, uint32_t to)
{
	return (x + to - 1) / to * to;
}

static bool
create(void)
{
	if (R(W6_CREATE_PRIORITY) != 0) {
		violation("an instance with a priority word that is not plain");
	}
	if (R(W6_CREATE_ADDR_EXT) != MEM_BASE >> 32) {
		violation("the addresses' top bits are wrong");
	}
	if (R(W6_CREATE_STREAM_PARAM) != 0xf || R(W6_CREATE_CORES) != 0x111 || R(W6_CREATE_SOURCE_OPTION) != 0) {
		violation("an instance set up wrongly");
	}
	if (R(W6_CREATE_TEMP) != (uint32_t)TEMP_BASE || R(W6_CREATE_TEMP_BYTES) != chip.temp || R(W6_CREATE_WORK_BYTES) != chip.work_enc) {
		violation("work memory that is not the block's");
	}
	M.nused = 0;
	claim(R(W6_CREATE_WORK), R(W6_CREATE_WORK_BYTES), "the work area");
	claim(R(W6_CREATE_STREAM), R(W6_CREATE_STREAM_BYTES), "the stream buffer");
	claim((uint32_t)TEMP_BASE, chip.temp, "the scratch area");
	claim(R(W6_CREATE_AR_TABLE), 1024, "the encoder's table");
	M.open = true;
	M.result = M.e_params_set = M.e_fb_set = M.e_ended = false;
	M.e_count = nqueue = 0;
	return true;
}

static bool
set_param(void)
{
	if (R(W6_OPTION) == W6_EP_OPTION_ALL) {
		if (M.e_params_set) {
			violation("every parameter twice");
		}
		memcpy(M.e_param, &M.reg[0x300 / 4], sizeof(M.e_param));
		M.e_params_set = true;
	} else if (R(W6_OPTION) != W6_EP_OPTION_CHANGE || R(W6_EP_ENABLE) != W6_EP_CHANGE_BIT_RATE || !M.e_fb_set) {
		violation("a change of a parameter nobody named");
	} else {
		M.e_param[(W6_EP_BIT_RATE - 0x300) / 4] = R(W6_EP_BIT_RATE);
	}
	M.e_success = 1;
	M.result = true;
	interrupt_raise(W6_INT_ENC_SET_PARAM);
	return true;
}

static bool
set_fb(void)
{
	uint32_t size = M.e_param[(W6_EP_SIZE - 0x300) / 4], w = size & 0xffff, h = size >> 16, n = (R(W6_FB_NUM) >> 16) + 1;
	bool hevc = M.std == W6_STD_HEVC_ENC, ten = ((M.e_param[(W6_EP_SPS - 0x300) / 4] >> 14) & 15) == 10;
	uint32_t coded_w = up(w, hevc ? 8 : 16), coded_h = up(h, hevc ? 8 : 16);
	uint32_t luma_stride = R(W6_FB_STRIDE) >> 16, chroma_stride = R(W6_FB_STRIDE) & 0xffff, motion;

	if (!M.e_params_set || M.e_fb_set || n != M.e_refs || (R(W6_FB_NUM) & 0xffff) != M.e_motion - 1 ||
	    R(W6_OPTION) != (1u << 4 | 1u << 3) || R(W6_FB_SIZE) != (coded_w << 16 | coded_h) || luma_stride < w || luma_stride % 64 != 0 ||
	    chroma_stride < w / 2 || chroma_stride % 16 != 0) {
		violation("reference pictures described wrongly");
	}
	motion = hevc ? up(w, 64) / 64 * (up(h, 64) / 64) * 128 : up(w, 512) / 512 * (up(h, 16) / 16) * 16;
	for (uint32_t i = 0; i < n && i < 31; i++) {
		uint32_t at = i * W6_FB_STEP, luma = luma_stride * up(h, 32), chroma = chroma_stride * up(h, 32);

		claim(R(W6_FB_LUMA + at), ten ? luma * 5 / 4 : luma, "a reference picture's luma");
		claim(R(W6_FB_CHROMA + at), ten ? chroma * 5 / 4 : chroma, "a reference picture's chroma");
		claim(R(W6_FB_LUMA_TABLE + at), up(w, 256) * up(h, 64) / 32, "a reference picture's luma table");
		claim(R(W6_FB_CHROMA_TABLE + at), up(w / 2, 256) * up(h, 64) / 32, "a reference picture's chroma table");
		claim(R(W6_FB_MOTION + at), motion, "a reference picture's motion vectors");
		claim(R(W6_FB_SMALL + at), up(w / 4, 16) * up(h / 4, 32), "a reference picture's small one");
		if (R(W6_FB_CR + i * W6_FB_CR_STEP) != 0xffffffffu ||
		    R(W6_FB_CR_TABLE + i * W6_FB_CR_STEP) - R(W6_FB_CHROMA_TABLE + at) != up(w / 2, 256) * up(h, 64) / 64) {
			violation("a reference picture's third plane");
		}
	}
	M.e_fb_set = true;
	return true;
}

static bool
picture(void)
{
	uint32_t index = R(W6_EN_SOURCE_INDEX), ten = ((M.e_param[(W6_EP_SPS - 0x300) / 4] >> 14) & 15) == 10;
	uint32_t format = 1u << 28 | 0xf000 | 2 | (ten ? 1u << 4 : 0);
	bool last = index == W6_EN_NO_SOURCE, hevc = M.std == W6_STD_HEVC_ENC;

	if (!M.e_fb_set || M.result) {
		violation("a picture out of turn");
	}
	if (R(W6_EN_STREAM) != M.used[1].at || R(W6_EN_STREAM_BYTES) != M.used[1].bytes || R(W6_EN_SRAM) != 3 ||
	    R(W6_EN_STREAM_OPTION) != 1u << 6 || R(W6_EN_SOURCE_FORMAT) != format || R(W6_OPTION) != 0 ||
	    R(W6_EN_CODE) != (last ? 0x403u : 3u) || (R(W6_EN_PICTURE) >> 28) != (hevc ? 3u : 0u) || R(W6_EN_MAP) != 0 ||
	    R(W6_EN_SEI0) != 0) {
		violation("a picture asked for wrongly");
	}
	if (!last) {
		uint32_t h = M.e_param[(W6_EP_SIZE - 0x300) / 4] >> 16, stride = R(W6_EN_SOURCE_STRIDE) & 0xffff;
		uint64_t top = MEM_BASE & ~0xffffffffull;
		uint32_t tag = 0;

		(void)mem_at(top | R(W6_EN_SOURCE_Y), stride * h);
		memcpy(&tag, mem_at(top | R(W6_EN_SOURCE_U), stride * h / 2), 4);
		if (R(W6_EN_SOURCE_STRIDE) >> 16 != stride || tag != R(W6_EN_STAMP)) {
			violation("a source that is not where the host says");
		}
		for (uint32_t i = 0; i < nqueue; i++) {
			if (queue[i].index == index) {
				violation("a source's number used while the block has it");
			}
		}
		if (nqueue < 16) {
			queue[nqueue].index = index;
			queue[nqueue].tag = tag;
			queue[nqueue].sync = (R(W6_EN_PICTURE) >> 20 & 7) == 7 || M.e_count == 0;
			nqueue++;
		}
		M.e_count++;
	}
	M.result = true;
	interrupt_raise(W6_INT_PICTURE);
	if (nqueue == 0 || (!last && nqueue <= M.e_delay)) {
		M.e_index = last ? W6_RE_INDEX_END : W6_RE_INDEX_DELAY;
		M.e_source = M.e_bytes = M.e_at = 0;
		return true;
	}
	struct coded c = { CODED_MAGIC, queue[0].tag, M.e_count };

	M.e_index = M.e_count % M.e_refs;
	M.e_source = queue[0].index;
	M.e_type = queue[0].sync ? 5 : 1;
	M.e_at = R(W6_EN_STREAM);
	M.e_bytes = sizeof(c);
	memcpy(mem_at((MEM_BASE & ~0xffffffffull) | M.e_at, sizeof(c)), &c, sizeof(c));
	memmove(&queue[0], &queue[1], sizeof(queue[0]) * 15);
	nqueue--;
	return true;
}

bool
model_enc_command(uint32_t cmd)
{
	switch (cmd) {
	case W6_CMD_CREATE:
		return create();
	case W6_CMD_ENC_SET_PARAM:
		return set_param();
	case W6_CMD_SET_FB:
		return set_fb();
	case W6_CMD_PICTURE:
		return picture();
	default:
		violation("a command an encoder does not have");
		return false;
	}
}

void
model_enc_result(void)
{
	memset(&M.reg[0x300 / 4], 0xee, 0x200);         /* what a command left there is gone */
	R(W6_RE_SUCCESS) = M.e_success;
	R(W6_RE_ERROR) = M.e_success ? 0 : 0x4001;
	R(W6_RE_FBC_COUNT) = M.e_refs;
	R(W6_RE_MOTION_COUNT) = M.e_motion;
	R(W6_RE_SOURCES) = M.e_sources;
	R(W6_RE_INDEX) = M.e_force_index != 0 ? M.e_force_index : M.e_index;
	R(W6_RE_READ) = M.e_force_at != 0 ? M.e_force_at : M.e_at;
	R(W6_RE_BYTES) = M.e_force_bytes != 0 ? M.e_force_bytes : M.e_bytes;
	R(W6_RE_SOURCE) = M.e_force_source != 0 ? M.e_force_source : M.e_source;
	R(W6_RE_TYPE) = 0x10000 | M.e_type;
	R(W6_RE_SKIPPED) = M.e_skipped;
	R(W6_RE_QP) = 27;
}
