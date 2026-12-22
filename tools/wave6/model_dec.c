// SPDX-License-Identifier: MIT-0
/* tools/wave6/model_dec.c: the decoder of the model firmware (tools/wave6/model.h says what the model is) */
#include "model.h"

#define R(at)   (M.reg[(at) / 4])

static uint32_t
bytes_of(uint32_t w, uint32_t h)
{
	return ((w + 31) & ~31u) * ((h + 31) & ~31u);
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
	if (R(W6_CREATE_STREAM_PARAM) != 0xf || R(W6_CREATE_CORES) != 0x111 || R(W6_CREATE_DISPLAY_MODE) > 1) {
		violation("an instance set up wrongly");
	}
	if (R(W6_CREATE_TEMP) != (uint32_t)TEMP_BASE || R(W6_CREATE_TEMP_BYTES) != chip.temp || R(W6_CREATE_WORK_BYTES) != chip.work_dec) {
		violation("work memory that is not the block's");
	}
	M.nused = 0;
	claim(R(W6_CREATE_WORK), R(W6_CREATE_WORK_BYTES), "the work area");
	claim(R(W6_CREATE_STREAM), R(W6_CREATE_STREAM_BYTES), "the stream buffer");
	claim((uint32_t)TEMP_BASE, chip.temp, "the scratch area");
	M.open = true;
	M.decode_order = R(W6_CREATE_DISPLAY_MODE) == 1;
	M.header = M.result = false;
	M.registered = 0;
	memset(M.pic, 0, sizeof(M.pic));
	return true;
}

/* what the host put in the stream buffer: `bytes` of it at least, or NULL */
static const void *
stream(uint32_t bytes)
{
	uint32_t from = R(W6_DEC_READ), to = R(W6_DEC_WRITE);

	if (from != M.used[1].at) {
		violation("a stream that does not start at the buffer");
	}
	if (to < from + bytes || to > M.used[1].at + M.used[1].bytes - 1024) {
		violation("a stream that is not in its buffer");
		return NULL;
	}
	return mem_at((MEM_BASE & ~0xffffffffull) | from, bytes);
}

static bool
init_seq(void)
{
	const struct hdr *h = stream(sizeof(*h));

	if (R(W6_DEC_STREAM_OPTION) != 1 || R(W6_OPTION) != 1) {
		violation("a header asked for wrongly");
	}
	memset(&M.hdr, 0, sizeof(M.hdr));
	if (h != NULL && h->magic == HDR_MAGIC) {
		M.hdr = *h;
	}
	M.header = true;
	M.result = true;
	interrupt_raise(W6_INT_INIT_SEQ);
	return true;
}

static bool
set_fb(void)
{
	uint32_t i = M.registered, num = i << 24 | i << 16 | i << 5 | i, w = M.hdr.width, h = M.hdr.height;
	uint32_t luma = bytes_of(M.hdr.depth > 8 ? w * 5 / 4 : w, h), table = ((w + 255) & ~255u) * ((h + 63) & ~63u) / 32;
	uint32_t half = ((w / 2 + 255) & ~255u) * ((h + 63) & ~63u) / 32, motion;

	if (M.std == W6_STD_HEVC_DEC) {
		motion = ((w + 255) & ~255u) / 16 * (((h + 63) & ~63u) / 16) * 16;
	} else {
		motion = ((w + 63) & ~63u) / 16 * (((h + 15) & ~15u) / 16) * 80;
	}
	if (!M.header || R(W6_FB_NUM) != num || i >= M.hdr.refs || i >= 31) {
		violation("a reference picture out of turn");
	}
	if (R(W6_OPTION) != (1u << 4 | (i == 0 ? 1u << 3 : 0)) || R(W6_FB_SIZE) != (w << 16 | h) ||
	    R(W6_FB_INFO) != (1u << 25 | M.hdr.depth << 21 | M.hdr.depth << 17) || R(W6_FB_CR) != 0xffffffffu ||
	    R(W6_FB_CR_TABLE) - R(W6_FB_CHROMA_TABLE) != half / 2) {
		violation("a reference picture described wrongly");
	}
	claim(R(W6_FB_LUMA), luma, "a reference picture's luma");
	claim(R(W6_FB_CHROMA), luma / 2, "a reference picture's chroma");
	claim(R(W6_FB_LUMA_TABLE), table, "a reference picture's luma table");
	claim(R(W6_FB_CHROMA_TABLE), half, "a reference picture's chroma table");
	claim(R(W6_FB_MOTION), motion, "a reference picture's motion vectors");
	M.registered++;
	return true;
}

static bool
set_disp(void)
{
	uint32_t depth = M.hdr.depth, stride = ((M.hdr.width * (depth > 8 ? 2 : 1)) + 31) & ~31u, n = 0;
	uint32_t format = 1u << 28 | 1u << 24 | 1u << 23 | (depth > 8 ? 1u << 20 : 0) | 1u << 16 | stride;

	if (M.registered < M.hdr.refs || R(W6_DISP_FORMAT) != format || R(W6_DISP_SIZE) != (M.hdr.width << 16 | M.hdr.height) ||
	    R(W6_DISP_INFO) != (depth << 22 | depth << 18 | 1u << 16) || R(W6_OPTION) != 0 || R(W6_DISP_PVRIC) != 0) {
		violation("a frame described wrongly");
	}
	while (n < 40 && M.pic[n].lent) {
		if (M.pic[n].y == R(W6_DISP_Y)) {
			violation("a frame the block holds given again");
		}
		n++;
	}
	if (n >= 24) {
		violation("more frames than the block holds");
		return false;
	}
	for (uint32_t i = 0; i < 40; i++) {
		if (M.pic[i].lent && M.pic[i].y == R(W6_DISP_Y)) {
			violation("a frame the block holds given again");
		}
	}
	M.pic[n] = (struct picture){ .y = R(W6_DISP_Y), .uv = R(W6_DISP_CB), .lent = true };
	return true;
}

/* "decode": the picture's number at the four ends of the frame */
static void
paint(const struct picture *p)
{
	uint64_t top = MEM_BASE & ~0xffffffffull;
	uint32_t stride = ((M.hdr.width * (M.hdr.depth > 8 ? 2 : 1)) + 31) & ~31u, rows = (M.hdr.height + 15) & ~15u;

	memcpy(mem_at(top | p->y, 4), &p->poc, 4);
	memcpy(mem_at((top | p->y) + stride * rows - 4, 4), &p->poc, 4);
	memcpy(mem_at(top | p->uv, 4), &p->poc, 4);
	memcpy(mem_at((top | p->uv) + stride * rows / 2 - 4, 4), &p->poc, 4);
}

/* the picture due to be shown: the lowest number waiting, once more wait than the stream reorders (or at the end) */
static void
show(bool drain)
{
	uint32_t waiting = 0;
	int first = -1;

	for (int i = 0; i < 40; i++) {
		if (M.pic[i].lent && M.pic[i].decoded) {
			waiting++;
			if (first < 0 || M.pic[i].poc < M.pic[first].poc) {
				first = i;
			}
		}
	}
	if (first >= 0 && (drain || M.decode_order || waiting > M.hdr.reorder)) {
		M.shown_y = M.pic[first].y;
		M.pic[first].lent = false;
	} else if (drain) {
		M.end = 1;
	}
}

static bool
picture(void)
{
	bool last = R(W6_DEC_STREAM_OPTION) == 3;
	const struct au *au = last ? NULL : stream(sizeof(*au));
	uint32_t i = 0;

	if (R(W6_DEC_WATCH) != (M.std == W6_STD_HEVC_DEC ? 0xf0020u : 0xf0000u) || R(W6_DEC_SRAM) != 3 || R(W6_OPTION) != 0 ||
	    R(W6_DEC_LAYERS) != 0 || (!last && R(W6_DEC_STREAM_OPTION) != 1)) {
		violation("a picture asked for wrongly");
	}
	if (last && R(W6_DEC_READ) != R(W6_DEC_WRITE)) {
		violation("a drain with stream left");
	}
	if (M.result) {
		violation("a picture before the last one's result was read");
	}
	M.shown_y = M.decoded_y = M.nreleased = M.odd_released = M.note = M.damage = M.end = 0;
	M.success = 1;
	if (au != NULL && (au->flags & AU_REFUSED)) {
		return false;
	}
	M.result = true;
	if (au != NULL && (au->flags & AU_HANG)) {
		return true;
	}
	interrupt_raise(W6_INT_PICTURE);
	if (last) {
		show(true);
		return true;
	}
	if (au == NULL || au->magic != AU_MAGIC || (au->flags & AU_FAILED)) {
		M.success = 0;
		return true;
	}
	if (au->flags & AU_RESIZE) {
		M.note = W6_NOTE_CHANGED;
		return true;
	}
	if (au->flags & AU_NO_FRAME) {
		M.note = W6_NOTE_NO_FRAME;
		return true;
	}
	while (i < 40 && (!M.pic[i].lent || M.pic[i].decoded)) {
		i++;
	}
	if (i == 40) {
		violation("an access unit with no frame to decode into");
		return true;
	}
	if (au->flags & AU_ODD_EMPTY) {
		M.shown_y = M.pic[i].y;
		return true;
	}
	if (au->flags & AU_RELEASE) {
		M.released[M.nreleased++] = M.pic[i].y;
		M.pic[i].lent = false;
		return true;
	}
	M.pic[i].decoded = true;
	M.pic[i].poc = au->poc;
	paint(&M.pic[i]);
	M.decoded_y = (au->flags & AU_ODD_DECODED) ? 0x1230 : M.pic[i].y;
	M.damage = (au->flags & AU_CONCEALED) ? 7u << 16 | 100 : 100;
	show(false);
	if (au->flags & AU_ODD_SHOWN) {
		M.shown_y = 0x4560;
	}
	if (au->flags & AU_RELEASE_MANY) {
		M.odd_released = 0x10000;
	}
	return true;
}

bool
model_dec_command(uint32_t cmd)
{
	switch (cmd) {
	case W6_CMD_CREATE:
		return create();
	case W6_CMD_INIT_SEQ:
		return init_seq();
	case W6_CMD_SET_FB:
		return set_fb();
	case W6_CMD_DEC_SET_DISP:
		return set_disp();
	case W6_CMD_PICTURE:
		return picture();
	case W6_CMD_FLUSH:
		memset(M.pic, 0, sizeof(M.pic));
		M.flushed = true;
		return true;
	default:
		violation("a command a decoder does not have");
		return false;
	}
}

void
model_dec_result(void)
{
	const struct hdr *h = &M.hdr;

	memset(&M.reg[0x300 / 4], 0xee, 0x200);         /* what a command left there is gone */
	if (M.registered == 0) {
		R(W6_RD_SUCCESS) = h->magic == HDR_MAGIC && !h->refuse;
		R(W6_RD_ERROR) = 0x5000;
		R(W6_RD_SIZE) = h->width << 16 | h->height;
		R(W6_RD_SAMPLES) = h->chroma << 8 | h->depth << 4 | 8;
		R(W6_RD_CROP_H) = h->crop_l << 16 | h->crop_r;
		R(W6_RD_CROP_V) = h->crop_t << 16 | h->crop_b;
		R(W6_RD_FBC_COUNT) = h->refs > 0 ? h->refs - (h->motion > 0) : 0;
		R(W6_RD_MOTION_COUNT) = h->refs;
		R(W6_RD_REORDER) = h->reorder;
		return;
	}
	R(W6_RD_SUCCESS) = M.success;
	R(W6_RD_ERROR) = M.success ? 0 : 0x4001;
	R(W6_RD_NOTE) = M.note;
	R(W6_RD_DAMAGE) = M.damage;
	R(W6_RD_DECODED) = M.decoded_y != 0;
	R(W6_RD_DECODED_AT) = M.decoded_y;
	R(W6_RD_SHOWN) = M.shown_y != 0;
	R(W6_RD_SHOWN_AT) = M.shown_y;
	R(W6_RD_RELEASED) = M.odd_released != 0 ? M.odd_released : M.nreleased;
	R(W6_RD_RELEASED_AT) = M.released[0];
	R(W6_RD_END) = M.end;
}
