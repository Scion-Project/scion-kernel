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

#endif /* HAKIOS_SWEETSURF_FORMAT_H */
