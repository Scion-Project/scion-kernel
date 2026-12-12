/*
 * SPDX-License-Identifier: MIT-0
 *
 * tools/ios27/hevcenc/hevcenc_core.h: one picture in, one HEVC (Main, 8 bits, 4:2:0) intra picture out, made by kvazaar
 * (BSD-3-Clause, fetched at a pinned commit by kvazaar.sh, never copied into this repository). The part of the S9's
 * software HEVC encoder (hevcenc27.c) that knows nothing of Apple's frameworks, so that the host test
 * (tools/hevcenc-test.sh) runs exactly this code on a computer and decodes what it makes with ffmpeg.
 *
 * Every picture is encoded on its own, as an IDR picture, by an encoder opened for it and closed after it: what a HEIC
 * image (one picture, or a grid of tiles, each a picture) needs, and nothing a picture before it can disturb. The
 * parameter sets depend only on the parameters (size, quantiser, colour), so pictures of one session share them.
 */
#ifndef HEVCENC_CORE_H
#define HEVCENC_CORE_H

#include <stddef.h>
#include <stdint.h>

enum hevcenc_layout {
	HEVCENC_NV12,           /* Y plane, then one plane of Cb,Cr pairs at half width and height (CoreVideo's 420v/420f) */
	HEVCENC_GRAY,           /* Y plane only (CoreVideo's L008): encoded as 4:2:0 with grey chroma, Main profile */
	HEVCENC_I420,           /* Y, Cb, Cr planes (the host test's input) */
};

struct hevcenc_params {
	int32_t width, height;  /* the picture's; odd sizes are padded by repeating the last column / row */
	int qp;                 /* 0..51; hevcenc_qp_for_quality() maps a VideoToolbox quality to one */
	int full_range;         /* 1: samples 0..255 (420f, L008); 0: video range (420v) */
	int primaries, transfer, matrix; /* ITU-T H.273 code points for the VUI, or -1 for "unspecified" */
	int threads;            /* kvazaar's worker threads; 0 lets it choose */
};

struct hevcenc_image {
	enum hevcenc_layout layout;
	const uint8_t *plane[3];
	size_t stride[3];       /* bytes from one row to the next, per plane */
};

/* what comes out: the three parameter sets, and the picture's slices as 4-byte big-endian length + NAL unit, each */
struct hevcenc_out {
	uint8_t *vps, *sps, *pps;
	size_t vps_bytes, sps_bytes, pps_bytes;
	uint8_t *picture;
	size_t picture_bytes;
	int coded_width, coded_height; /* the size the stream says (the picture's, rounded up to even) */
};

int hevcenc_qp_for_quality(double quality);

/* 0 with *out filled (free it with hevcenc_out_free), or -1 with why[] said */
int hevcenc_encode(const struct hevcenc_params *params, const struct hevcenc_image *image, struct hevcenc_out *out,
    char *why, size_t why_size);
void hevcenc_out_free(struct hevcenc_out *out);

/*
 * The NAL units of an Annex B byte stream, one call per unit: *at is where to start (0 at first), the unit's bytes and
 * length are given back without the start code, its type in *type. 0 when there is no more.
 */
int hevcenc_next_nal(const uint8_t *stream, size_t bytes, size_t *at, const uint8_t **nal, size_t *nal_bytes, int *type);

#endif
