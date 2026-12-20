/*
 * SPDX-License-Identifier: MIT-0
 *
 * tools/ios27/video/mfc27test.h: what mfc27test.m (the test) and mfc27test_mp4.m (the tool's own MP4 reader) share: a run
 * of one clip.
 */
#ifndef MFC27TEST_H
#define MFC27TEST_H

#import <AVFoundation/AVFoundation.h>
#import <CoreMedia/CoreMedia.h>
#import <VideoToolbox/VideoToolbox.h>

struct run {
	const char *name;
	uint32_t *expected;
	int count;
	int shown, right, wrong, dropped, errors, reported;
	bool list;
	double fps;
	VTDecompressionSessionRef session;
	NSMutableArray *samples;
	CMVideoFormatDescriptionRef format;
	uint32_t codec;                 /* HAKIOS_MFC_CODEC_H264 or _HEVC: the clip's */
};

/* the clip read by the tool itself, for when AVAssetReader gives no track: samples, format, rate and codec into *r */
bool load_mp4(struct run *r, const char *path);

#endif
