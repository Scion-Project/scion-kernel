/*
 * SPDX-License-Identifier: MIT-0
 *
 * tools/ios27/video/mfc27test_mp4.m: mfc27test's own reader of an MP4 file (docs/ios27/VIDEO.md).
 */
#include <fcntl.h>
#include <stdlib.h>

#include "hakios.mfc_dev.h"
#include "mfc27test.h"

/*
 * ---- the file, read here ----
 * AVAssetReader gives a command-line tool no track on this port (phone 2, 13 Dec 2026: "no video track to read" for
 * every file, Apple's own .mov included, as root and as mobile). So when it gives none the tool reads the MP4 itself:
 * the first video track with an 'avc1' or 'hvc1' ('hev1') description, its samples in decode order with their times (stts, ctts), which
 * are sync (stss) and where (stsc, stsz, stco/co64). Presentation times start at 0, as ffmpeg's frames are counted.
 */
static uint32_t
be32(const uint8_t *p)
{
	return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

/* the first box `type` in [p, end): its payload, and where the box ends; NULL when there is none */
static const uint8_t *
mp4_box(const uint8_t *p, const uint8_t *end, const char *type, const uint8_t **box_end)
{
	while (end - p >= 8) {
		uint64_t size = be32(p);
		const uint8_t *body = p + 8;

		if (size == 1 && end - p >= 16) {
			size = (uint64_t)be32(p + 8) << 32 | be32(p + 12);
			body = p + 16;
		} else if (size == 0) {
			size = (uint64_t)(end - p);
		}
		if (size < (uint64_t)(body - p) || size > (uint64_t)(end - p)) {
			return NULL;
		}
		if (memcmp(p + 4, type, 4) == 0) {
			*box_end = p + size;
			return body;
		}
		p += size;
	}
	return NULL;
}

/* a full box's table inside stbl: its entries after the version, flags and (when `counted`) the count; NULL when short */
static const uint8_t *
mp4_table(const uint8_t *stbl, const uint8_t *stbl_end, const char *type, uint32_t entry, uint32_t *count)
{
	const uint8_t *e = NULL, *t = mp4_box(stbl, stbl_end, type, &e);

	*count = 0;
	if (t == NULL || e - t < 8) {
		return NULL;
	}
	*count = be32(t + 4);
	return (uint64_t)*count * entry <= (uint64_t)(e - t - 8) ? t + 8 : NULL;
}

bool
load_mp4(struct run *r, const char *path)
{
	NSData *file = [NSData dataWithContentsOfFile:[NSString stringWithUTF8String:path]];
	const uint8_t *data = file.bytes, *end = data + file.length, *e = NULL, *me = NULL, *te = NULL, *se = NULL;
	const uint8_t *moov = file != nil ? mp4_box(data, end, "moov", &me) : NULL, *trak = NULL, *stbl = NULL, *avcc = NULL;
	const uint8_t *stts, *ctts, *stss, *stsc, *stsz, *stco, *co64, *sets[16], *hvcc = NULL;
	uint32_t timescale = 0, n_stts, n_ctts, n_stss, n_stsc, n_stco, n_co64, fixed = 0, count = 0, nsets = 0;
	size_t set_sizes[16];
	CMVideoFormatDescriptionRef format = NULL;
	int64_t *cts = NULL, dts = 0, first = INT64_MAX, total = 0;
	uint64_t at = 0;
	uint32_t *delta = NULL;

	for (const uint8_t *p = moov; p != NULL && (trak = mp4_box(p, me, "trak", &te)) != NULL; p = te) {
		const uint8_t *mdia_end = NULL, *mdia = mp4_box(trak, te, "mdia", &mdia_end);
		const uint8_t *hdlr = mdia != NULL ? mp4_box(mdia, mdia_end, "hdlr", &e) : NULL;
		const uint8_t *mdhd = hdlr != NULL && e - hdlr >= 12 && memcmp(hdlr + 8, "vide", 4) == 0 ? mp4_box(mdia, mdia_end, "mdhd", &e) : NULL;
		const uint8_t *minf_end = NULL, *minf = mdhd != NULL && e - mdhd >= (mdhd[0] == 1 ? 32 : 20) ? mp4_box(mdia, mdia_end, "minf", &minf_end) : NULL;
		const uint8_t *stsd = NULL;

		stbl = minf != NULL ? mp4_box(minf, minf_end, "stbl", &se) : NULL;
		stsd = stbl != NULL ? mp4_box(stbl, se, "stsd", &e) : NULL;
		if (stsd != NULL && e - stsd >= 16 + 86 && memcmp(stsd + 12, "avc1", 4) == 0) {
			timescale = be32(mdhd + (mdhd[0] == 1 ? 20 : 12));
			avcc = mp4_box(stsd + 8 + 86, stsd + 8 + be32(stsd + 8) <= e ? stsd + 8 + be32(stsd + 8) : e, "avcC", &e);
			break;
		}
		if (stsd != NULL && e - stsd >= 16 + 86 && (memcmp(stsd + 12, "hvc1", 4) == 0 || memcmp(stsd + 12, "hev1", 4) == 0)) {
			timescale = be32(mdhd + (mdhd[0] == 1 ? 20 : 12));
			hvcc = mp4_box(stsd + 8 + 86, stsd + 8 + be32(stsd + 8) <= e ? stsd + 8 + be32(stsd + 8) : e, "hvcC", &e);
			break;
		}
		stbl = NULL;
	}
	if (stbl == NULL || timescale == 0 || (avcc == NULL && hvcc == NULL) || (avcc != NULL && e - avcc < 7) || (hvcc != NULL && e - hvcc < 23)) {
		return false;
	}
	/* hvcC (ISO 14496-15): 22 bytes, the count of arrays, then each array: its NAL type, a count, and the sets with 2-byte lengths */
	if (hvcc != NULL) {
		const uint8_t *p = hvcc + 23;

		for (uint32_t arrays = hvcc[22]; arrays > 0 && e - p >= 3; arrays--) {
			uint32_t k = (uint32_t)p[1] << 8 | p[2];

			for (p += 3; k > 0 && e - p >= 2 && nsets < 16; k--) {
				const uint32_t len = (uint32_t)p[0] << 8 | p[1];
				if (len > (uint64_t)(e - p - 2)) {
					return false;
				}
				sets[nsets] = p + 2, set_sizes[nsets++] = len, p += 2 + len;
			}
		}
		if (nsets < 3 || CMVideoFormatDescriptionCreateFromHEVCParameterSets(NULL, nsets, sets, set_sizes, (hvcc[21] & 3) + 1, NULL, &format) != noErr) {
			return false;
		}
		r->codec = HAKIOS_MFC_CODEC_HEVC;
	}
	/* avcC: the parameter sets, each with a 2-byte length; then the tables */
	if (avcc != NULL) {
		const uint8_t *p = avcc + 5;

		for (int pass = 0; pass < 2 && p < e; pass++) {
			for (uint32_t k = *p++ & (pass == 0 ? 0x1f : 0xff); k > 0 && e - p >= 2 && nsets < 8; k--) {
				const uint32_t len = (uint32_t)p[0] << 8 | p[1];
				if (len > (uint64_t)(e - p - 2)) {
					return false;
				}
				sets[nsets] = p + 2, set_sizes[nsets++] = len, p += 2 + len;
			}
		}
	}
	if (avcc != NULL && (nsets < 2 || CMVideoFormatDescriptionCreateFromH264ParameterSets(NULL, nsets, sets, set_sizes, (avcc[4] & 3) + 1, &format) != noErr)) {
		return false;
	}
	stts = mp4_table(stbl, se, "stts", 8, &n_stts);
	ctts = mp4_table(stbl, se, "ctts", 8, &n_ctts);
	stss = mp4_table(stbl, se, "stss", 4, &n_stss);
	stsc = mp4_table(stbl, se, "stsc", 12, &n_stsc);
	stco = mp4_table(stbl, se, "stco", 4, &n_stco);
	co64 = mp4_table(stbl, se, "co64", 8, &n_co64);
	{
		const uint8_t *z = mp4_box(stbl, se, "stsz", &e);       /* a size for all, or a count and a size each */

		if (z == NULL || e - z < 12) {
			return false;
		}
		fixed = be32(z + 4), count = be32(z + 8), stsz = z + 12;
		if (fixed == 0 && (uint64_t)count * 4 > (uint64_t)(e - stsz)) {
			return false;
		}
	}
	if (stts == NULL || stsc == NULL || (stco == NULL && co64 == NULL) || count == 0 || count > 100000) {
		return false;
	}
	cts = calloc(count, sizeof(*cts)), delta = calloc(count, sizeof(*delta));
	for (uint32_t i = 0, k = 0, left = 0; i < count; i++, left--) {          /* decode times, and each sample's length */
		for (; left == 0 && k < n_stts; k++) {
			left = be32(stts + 8 * k), delta[i] = be32(stts + 8 * k + 4);
		}
		delta[i] = left != 0 && i > 0 && delta[i] == 0 ? delta[i - 1] : delta[i];
		cts[i] = dts, dts += delta[i], total += delta[i];
		left += left == 0;
	}
	for (uint32_t i = 0, k = 0, left = 0; ctts != NULL && i < count; i++, left--) {    /* shown later than decoded by */
		int32_t off = 0;

		for (; left == 0 && k < n_ctts; k++) {
			left = be32(ctts + 8 * k);
		}
		off = k > 0 ? (int32_t)be32(ctts + 8 * (k - 1) + 4) : 0;
		cts[i] += off;
		left += left == 0;
	}
	for (uint32_t i = 0; i < count; i++) {
		first = cts[i] < first ? cts[i] : first;
	}
	r->samples = [NSMutableArray array];
	for (uint32_t i = 0, chunk = 0, in_chunk = 0, k = 0, key = 0; i < count; i++, in_chunk++) {
		const uint32_t per = be32(stsc + 12 * k + 4);
		const size_t size = fixed != 0 ? fixed : be32(stsz + 4 * i);
		CMSampleTimingInfo timing = { CMTimeMake(delta[i], (int32_t)timescale), CMTimeMake(cts[i] - first, (int32_t)timescale),
			                      kCMTimeInvalid };
		CMBlockBufferRef block = NULL;
		CMSampleBufferRef sample = NULL;
		bool sync = stss == NULL;

		if (i == 0 || in_chunk == per) {                                 /* the next chunk, and its run of the stsc */
			chunk += i != 0, in_chunk = 0;
			while (k + 1 < n_stsc && chunk + 1 >= be32(stsc + 12 * (k + 1))) {
				k++;
			}
			if (chunk >= (stco != NULL ? n_stco : n_co64)) {
				break;
			}
			at = stco != NULL ? be32(stco + 4 * chunk) : (uint64_t)be32(co64 + 8 * chunk) << 32 | be32(co64 + 8 * chunk + 4);
		}
		for (; key < n_stss && be32(stss + 4 * key) < i + 1; key++) {
		}
		sync = sync || (key < n_stss && be32(stss + 4 * key) == i + 1);
		if (at > file.length || size > file.length - at ||
		    CMBlockBufferCreateWithMemoryBlock(NULL, NULL, size, NULL, NULL, 0, size, kCMBlockBufferAssureMemoryNowFlag, &block) != noErr ||
		    CMBlockBufferReplaceDataBytes(data + at, block, 0, size) != noErr ||
		    CMSampleBufferCreateReady(NULL, block, format, 1, 1, &timing, 1, &size, &sample) != noErr) {
			if (block != NULL) {
				CFRelease(block);
			}
			break;
		}
		if (!sync) {
			CFMutableDictionaryRef d = (CFMutableDictionaryRef)CFArrayGetValueAtIndex(CMSampleBufferGetSampleAttachmentsArray(sample, true), 0);
			CFDictionarySetValue(d, kCMSampleAttachmentKey_NotSync, kCFBooleanTrue);
			CFDictionarySetValue(d, kCMSampleAttachmentKey_DependsOnOthers, kCFBooleanTrue);
		}
		[r->samples addObject:(__bridge id)sample];
		CFRelease(sample);
		CFRelease(block);
		at += size;
	}
	free(cts), free(delta);
	r->fps = total > 0 ? (double)count * timescale / (double)total : 30;
	r->format = format;
	printf("mfc27test: %s: read here (AVAssetReader gave no track): %lu of %u samples\n", path, (unsigned long)r->samples.count, count);
	return r->samples.count == count;
}
