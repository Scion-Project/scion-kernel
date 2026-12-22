// SPDX-License-Identifier: MIT-0
/*
 * drivers/media/wave6/hakios.wave6_mem.h: the memory a Wave6 session needs and where in its region each part goes, and
 * the checks on the firmware file. Plain C, no register (tools/wave6-mem-test.sh).
 *
 * The block keeps its reference pictures for itself, compressed ("FBC"): two planes, a table for each, and the motion
 * vectors of each. The client's surfaces are only where finished pictures are written in plain rows, so a frame that
 * has been shown is free at once, reference or not. (The S9's MFC is the other way round: its references are the
 * client's frames.) The price is memory: six 1920x1088 pictures take 19 MB for HEVC, 22 for H.264.
 *
 * The sizes are the ones NXP's public driver for the i.MX95's Wave6 uses. Three are more than it asks for, on purpose:
 * ten-bit pictures get 5/4 of the eight-bit size (its rule takes the width in pixels for both, and it lists no ten-bit
 * output), an encoder's picture has rows as long as the stride the block is told (its rule leaves them shorter), and
 * every part starts on a page.
 */
#ifndef HAKIOS_WAVE6_MEM_H
#define HAKIOS_WAVE6_MEM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "hakios.vcodec.h"
#include "hakios.wave6_regs.h"

#define W6_PAGE                 4096u
#define W6_AR_BYTES             1024u           /* the encoder's table for its arithmetic coder */
#define W6_STREAM_PAD           1024u           /* left free after a stream: the block may read ahead */
#define W6_STREAM_MIN           (256u << 10)
#define W6_STRIDE_ALIGN         32u
#define W6_ROW_ALIGN            16u
#define W6_FIRMWARE_MIN         (64u << 10)

static inline uint64_t
wave6_up(uint64_t x, uint64_t to)
{
	return (x + to - 1) & ~(to - 1);
}

/* ---- one of the block's own pictures ---- */

/* the strides an encoder's pictures are given with (W6_FB_STRIDE), in pixels */
static inline uint32_t
wave6_enc_luma_stride(uint32_t width)
{
	return (uint32_t)wave6_up((uint64_t)width + 63, 64);
}

static inline uint32_t
wave6_enc_chroma_stride(uint32_t width)
{
	return (uint32_t)wave6_up((uint64_t)width + 31, 32) / 2;
}

struct wave6_ref_bytes {
	uint32_t luma, chroma, luma_table, chroma_table, motion;
	uint32_t small;                 /* the encoder's quarter-size picture; 0 for a decoder */
};

/* the sizes for a width x height picture, at most 8192 a side. Every one is on more than a codec's 8 or 16. */
static inline struct wave6_ref_bytes
wave6_ref_size(uint32_t std, uint32_t width, uint32_t height, uint32_t depth)
{
	struct wave6_ref_bytes r = { 0 };
	bool encode = std == W6_STD_HEVC_ENC || std == W6_STD_H264_ENC;
	uint64_t w = width, h = height, stride, half, rows;

	stride = encode ? wave6_enc_luma_stride(width) : wave6_up(w, 32);
	half = encode ? wave6_enc_chroma_stride(width) : stride / 2;
	rows = wave6_up(h, 32);
	r.luma = (uint32_t)(wave6_up(depth > 8 ? stride * 5 / 4 : stride, 32) * rows);
	r.chroma = (uint32_t)(wave6_up(depth > 8 ? half * 5 / 4 : half, 32) * rows);
	r.luma_table = (uint32_t)wave6_up(wave6_up(w, 256) * wave6_up(h, 64) / 32, 16);
	r.chroma_table = (uint32_t)wave6_up(wave6_up((w + 1) / 2, 256) * wave6_up(h, 64) / 32, 16);
	switch (std) {
	case W6_STD_HEVC_DEC:
		r.motion = (uint32_t)(wave6_up(w, 256) / 16 * (wave6_up(h, 64) / 16) * 16);
		break;
	case W6_STD_H264_DEC:
		r.motion = (uint32_t)(wave6_up(w, 64) / 16 * (wave6_up(h, 16) / 16) * 80);
		break;
	case W6_STD_HEVC_ENC:
		r.motion = (uint32_t)(wave6_up(w, 64) / 64 * (wave6_up(h, 64) / 64) * 128);
		break;
	default:
		r.motion = (uint32_t)(wave6_up(w, 512) / 512 * (wave6_up(h, 16) / 16) * 16);
		break;
	}
	if (encode) {
		r.small = (uint32_t)(wave6_up((w + 3) / 4, 16) * wave6_up((h + 3) / 4, 32));
	}
	return r;
}

struct wave6_ref {
	uint32_t luma, chroma, luma_table, chroma_table, chroma_half, motion, small;
};

/* ---- a session's region ---- */

/* addresses as the block sees them: 40 bits, of which a register holds 32, so a region stays inside one 4 GB window */
struct wave6_arena {
	uint64_t base, end, at;
};

static inline bool
wave6_arena_open(struct wave6_arena *a, uint64_t base, uint64_t bytes)
{
	if (base == 0 || bytes == 0 || (base & (W6_PAGE - 1)) != 0 || (bytes & (W6_PAGE - 1)) != 0 || base >> 40 != 0 ||
	    bytes > 0x100000000ull || (base & 0xffffffffu) + bytes > 0x100000000ull) {
		return false;
	}
	a->base = a->at = base;
	a->end = base + bytes;
	return true;
}

/* `bytes` on pages of their own, or 0: they do not fit */
static inline uint64_t
wave6_arena_take(struct wave6_arena *a, uint64_t bytes)
{
	uint64_t at = a->at, room = a->end - a->at;

	if (bytes == 0 || bytes > room || wave6_up(bytes, W6_PAGE) > room) {
		return 0;
	}
	a->at = at + wave6_up(bytes, W6_PAGE);
	return at;
}

/* whether [at, at + bytes) is in the same 4 GB window as the session */
static inline bool
wave6_same_window(const struct wave6_arena *a, uint64_t at, uint64_t bytes)
{
	return at != 0 && at >> 32 == a->base >> 32 && bytes <= 0x100000000ull - (at & 0xffffffffu);
}

/* what one picture and its companions take of an arena */
static inline uint64_t
wave6_ref_total(const struct wave6_ref_bytes *b)
{
	return wave6_up(b->luma, W6_PAGE) + wave6_up(b->chroma, W6_PAGE) + wave6_up(b->luma_table, W6_PAGE) +
	    wave6_up(b->chroma_table, W6_PAGE) + wave6_up(b->motion, W6_PAGE) + wave6_up(b->small, W6_PAGE);
}

/* `count` pictures laid out, all or none */
static inline bool
wave6_refs_take(struct wave6_arena *a, const struct wave6_ref_bytes *b, uint32_t count, struct wave6_ref *refs)
{
	if (count == 0 || count > W6_FB_MAX || wave6_ref_total(b) > (a->end - a->at) / count) {
		return false;
	}
	for (uint32_t i = 0; i < count; i++) {
		refs[i].luma = (uint32_t)wave6_arena_take(a, b->luma);
		refs[i].chroma = (uint32_t)wave6_arena_take(a, b->chroma);
		refs[i].luma_table = (uint32_t)wave6_arena_take(a, b->luma_table);
		refs[i].chroma_table = (uint32_t)wave6_arena_take(a, b->chroma_table);
		refs[i].chroma_half = refs[i].chroma_table + b->chroma_table / 2;
		refs[i].motion = (uint32_t)wave6_arena_take(a, b->motion);
		refs[i].small = b->small != 0 ? (uint32_t)wave6_arena_take(a, b->small) : 0;
	}
	return true;
}

/* what a session's region has to hold: its work area, the stream buffer, `count` pictures, the encoder's table */
static inline uint64_t
wave6_session_bytes(uint32_t std, uint32_t work, uint32_t stream, uint32_t width, uint32_t height, uint32_t depth, uint32_t count)
{
	struct wave6_ref_bytes b = wave6_ref_size(std, width, height, depth);

	return wave6_up(work, W6_PAGE) + wave6_up(stream, W6_PAGE) + count * wave6_ref_total(&b) + (b.small != 0 ? W6_PAGE : 0);
}

/* ---- the firmware file ---- */

/*
 * Whether this can be the block's firmware: the user's own copy, read from the root. It has no header the public
 * sources describe (both drivers copy it as it is to the start of its memory), so this only turns away what is
 * plainly something else. NULL, or what is wrong. The block's own answer to INIT and its version are the real check.
 */
static inline const char *
wave6_firmware_wrong(const uint8_t *file, size_t bytes, size_t most)
{
	size_t zeros = 0;

	if (file == NULL || bytes < W6_FIRMWARE_MIN) {
		return "too short for the codec's firmware";
	}
	if (bytes > most) {
		return "longer than the codec's firmware memory";
	}
	if ((file[0] == 0x7f && file[1] == 'E' && file[2] == 'L' && file[3] == 'F') || (file[0] == 'P' && file[1] == 'K') ||
	    (file[0] == 0x1f && file[1] == 0x8b) || (file[0] == 0x28 && file[1] == 0xb5 && file[2] == 0x2f && file[3] == 0xfd)) {
		return "a container, not the raw image the codec's processor runs";
	}
	for (size_t i = 0; i < W6_PAGE; i++) {
		zeros += file[i] == 0;
	}
	if (zeros == W6_PAGE) {
		return "its first page is empty";
	}
	return NULL;
}

#endif /* HAKIOS_WAVE6_MEM_H */
