/* SPDX-License-Identifier: MIT-0 */
/*
 * Which IOSurface pixel formats the IOSurface stand-in refuses to make, for sweetsurfcomp=N. Plain C over integers, no
 * kernel: the kernel's iokit/Kernel/arm/SweetSurface.cpp (the xnu fork) calls it from its create call (user client
 * selector 0), and tools/sweetsurf_format_test.c checks it on a host. NOT run on a phone when written (12 Dec 2026).
 *
 * Why. iOS spells its GPU-compressed surface layouts as pixel formats whose first byte is punctuation: '&' for the
 * lossless ones ('&BGA' BGRA8, '&RhA' RGBA16 float, '&b38', '&w3r', '&l1r', '&8v0', '&8f0', ...), and '-', '/', '|',
 * '[', ']', '{', '}' for the lossy ones. On an iPhone12,1 / t8030 identity, which is what we present, Core Animation
 * turns IOSurface compression on in every process (its "IOSurface Compression Enabled" check keys on the chip id).
 * The only exceptions are the processes HotMetal2 lists in /var/local/mtl2-clients, where it sets
 * CAEnableIOSurfaceCompression to false. SBRendererService, which draws the wallpaper/poster snapshots, asks for '&RhA'
 * surfaces and WebKit for '&w3r' and '&b38' (seen on iDroid's phones; on ours, not yet looked for).
 * The stand-in has no format table. Before this it made such a surface as plain linear memory (4 bytes an element
 * unless told otherwise) and answered success. Nothing on the S9 compresses or decompresses those tiles, so whatever
 * reads them back (Core Animation's CGImage data provider decodes the compressed formats through a converter; the GPU
 * bridge samples them as linear) gets zeros or garbage. iDroid's kernel answers kIOReturnUnsupported to every format
 * whose top byte is '&', and the callers then retry with the linear format. That is what this does by default.
 *
 * sweetsurfcomp=N (boot argument; read once):
 *   0  accept every format (the old behaviour, a way back)
 *   1  refuse the lossless-compressed spellings, top byte '&' (default; what iDroid does)
 *   2  also refuse the lossy spellings, top byte '-', '/', '|', '[', ']', '{' or '}' (not seen asked for on our phones;
 *      the callers' retry for them is not known)
 * Any other value counts as the default.
 * The refusal is kIOReturnUnsupported (0xe00002c7), as iDroid's is; the stand-in's other create failures stay
 * kIOReturnBadArgument / kIOReturnNoMemory.
 */
#ifndef HAKIOS_SWEETSURF_FORMAT_H
#define HAKIOS_SWEETSURF_FORMAT_H

#include <stdint.h>

#define SSF_ACCEPT_ALL          0u      /* sweetsurfcomp=0 */
#define SSF_REFUSE_LOSSLESS     1u      /* sweetsurfcomp=1, the default */
#define SSF_REFUSE_COMPRESSED   2u      /* sweetsurfcomp=2 */
#define SSF_MODE_DEFAULT        SSF_REFUSE_LOSSLESS
#define SSF_LOG_FIRST           32u     /* refusals logged one by one; then only the 64th, 128th, 256th, ... */

/* the mode for a boot argument: `found` is whether sweetsurfcomp= was given, `value` its value */
static inline uint32_t
ssf_mode(int found, uint32_t value)
{
	if (!found || value > SSF_REFUSE_COMPRESSED) {
		return SSF_MODE_DEFAULT;
	}
	return value;
}

/* the first byte of a lossy-compressed spelling */
static inline int
ssf_lossy_prefix(uint32_t top)
{
	switch (top) {
	case '-': case '/': case '|': case '[': case ']': case '{': case '}':
		return 1;
	default:
		return 0;
	}
}

/* 1 when `format` (IOSurfacePixelFormat) is one of Apple's compressed spellings */
static inline int
ssf_compressed(uint32_t format)
{
	uint32_t top = format >> 24;
	return top == '&' || ssf_lossy_prefix(top);
}

/* 1 when the stand-in refuses to make a surface of `format` in `mode` */
static inline int
ssf_refused(uint32_t mode, uint32_t format)
{
	uint32_t top = format >> 24;
	if (mode == SSF_ACCEPT_ALL) {
		return 0;
	}
	if (top == '&') {
		return 1;
	}
	return mode == SSF_REFUSE_COMPRESSED && ssf_lossy_prefix(top);
}

/* whether the n-th refusal (1, 2, ...) is logged: the first SSF_LOG_FIRST, then every power of two */
static inline int
ssf_log_refusal(uint32_t n)
{
	return n != 0 && (n <= SSF_LOG_FIRST || (n & (n - 1)) == 0);
}

/* `format` as four characters for a log line, '?' for a byte that does not print, NUL-terminated */
static inline void
ssf_fourcc(uint32_t format, char out[5])
{
	for (int i = 0; i < 4; i++) {
		uint32_t c = (format >> (24 - 8 * i)) & 0xff;
		out[i] = (c >= 0x20 && c < 0x7f) ? (char)c : '?';
	}
	out[4] = 0;
}

/*
 * How large a surface the stand-in makes: sweetsurfdim=N (boot argument; read once). Added 13 Dec 2026, NOT run on a
 * phone when written.
 *
 * Why. The stand-in refused every surface wider or taller than 16384 with kIOReturnBadArgument. That number is the
 * largest picture it tells callers about (the maxima of its limits call), but iOS also makes surfaces that are not
 * pictures: one row of bytes used as a plain buffer. News asked for one of 18432 x 1 in 'L008' (8-bit, 18432 bytes),
 * was refused, and aborted, twice (phone 2, 12 Dec 2026). A real IOSurface bounds such a request by its memory, not by
 * a picture's side.
 *   absent, or a value outside 16384 .. 16777216   16384 a side, as before (default)
 *   N in 16384 .. 16777216                          a side may be up to N; the memory checks are the same as before
 * The memory a surface or a plane may take stays bounded by the stand-in's allocation limit, and what the stand-in
 * publishes as its maxima stays 16384 (Core Animation and Core Image size their pictures from those).
 * With a side of at most 16777216 and at most 64 bytes an element, a row is at most 2^30 bytes and fits 32 bits.
 */
#define SSF_DIM_DEFAULT         16384u
#define SSF_DIM_MOST            (1u << 24)

/* the largest side create accepts: `found` is whether sweetsurfdim= was given, `value` its value */
static inline uint32_t
ssf_create_dim(int found, uint32_t value)
{
	if (!found || value < SSF_DIM_DEFAULT || value > SSF_DIM_MOST) {
		return SSF_DIM_DEFAULT;
	}
	return value;
}

/* 1 when a surface or plane of width x height may be made with the largest side `most` */
static inline int
ssf_dims_ok(uint32_t width, uint32_t height, uint32_t most)
{
	return width <= most && height <= most;
}

/*
 * The bytes of `rows` rows of `bytes_per_row`: 1 and *out when that is at most `most` bytes, 0 otherwise (*out is not
 * written). The product is taken in 64 bits: in 32 it wraps, and a plane would say it is smaller than its rows are.
 */
static inline int
ssf_span(uint32_t bytes_per_row, uint32_t rows, uint64_t most, uint32_t *out)
{
	uint64_t n = (uint64_t)bytes_per_row * rows;
	if (n > most || n > 0xffffffffull) {
		return 0;
	}
	*out = (uint32_t)n;
	return 1;
}

#endif /* HAKIOS_SWEETSURF_FORMAT_H */
