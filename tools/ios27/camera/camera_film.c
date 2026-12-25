/*
 * SPDX-License-Identifier: MIT-0
 *
 * Films on the S9 with the chip's H.264 encoder (cam.dylib in cameracaptured, iOS 27). Three methods of CMCapture's, each only
 * replaced when that encoder was registered (camera_encode.c); without it, and on a phone that has none, all is as before:
 *   the film's settings: HEVC of the whole picture (1504x1128), which the software encoder makes at a few pictures a second,
 *     become H.264 at 1280x720 (or upright), 10 Mbit a second, a key picture each second, no reordering;
 *   the compressor: when the block could not be had and software encodes after all, it falls behind the camera (17 to 26
 *     pictures of 30) and the pictures waited for it with no end: memory, and a film saved long after it was stopped. One that
 *     comes a quarter of a second late is left out, never one with the recording's own marks (camera_film.h);
 *   the audio source: CoreAudio's sample time jumps at its start by as much as the phone has been on, the node filled the jump
 *     with silence, one block of 382 MB, and the process was killed for its memory in the middle of a film. The node has a
 *     switch for it, _silenceFramesFillingDisabled, set here before it starts.
 *
 * From danstronics' tree (https://github.com/danstronics/ios27-s9plus-exynos, 25 December 2026, in its camera27.c), where it
 * runs on his S9+. NOT RUN ON A PHONE OF OURS.
 */
#include <CoreFoundation/CoreFoundation.h>
#include <CoreMedia/CoreMedia.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>

#include "camera_encode.h"
#include "camera_film.h"

void hakios_camera_say(const char *format, ...) __attribute__((format(printf, 1, 2)));    /* camera_say.c */
#define say hakios_camera_say

static id (*original_settings)(id, SEL);
static void (*original_compress)(id, SEL, void *, id);
static BOOL (*original_audio_start)(id, SEL, id *);

static void
set_number(CFMutableDictionaryRef d, CFStringRef key, int value)
{
	CFNumberRef n = CFNumberCreate(NULL, kCFNumberIntType, &value);

	CFDictionarySetValue(d, key, n);
	CFRelease(n);
}

static int
number_of(CFDictionaryRef d, CFStringRef key)
{
	CFTypeRef v = CFDictionaryGetValue(d, key);
	int n = 0;

	return v != NULL && CFGetTypeID(v) == CFNumberGetTypeID() && CFNumberGetValue(v, kCFNumberIntType, &n) ? n : 0;
}

/* -[FigCaptureMovieFileRecordingSettings videoSettings] */
static id
film_settings(id self, SEL selector)
{
	static _Atomic bool said;
	CFDictionaryRef d = (CFDictionaryRef)original_settings(self, selector), from;
	int width, height, rate, to_width, to_height;

	if (d == NULL || CFGetTypeID(d) != CFDictionaryGetTypeID()) {
		return (id)d;
	}
	width = number_of(d, CFSTR("AVVideoWidthKey"));
	height = number_of(d, CFSTR("AVVideoHeightKey"));
	if (!camera_film_size(width, height, &to_width, &to_height)) {
		return (id)d;
	}
	CFMutableDictionaryRef m = CFDictionaryCreateMutableCopy(NULL, 0, d);
	CFMutableDictionaryRef c = CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);

	from = CFDictionaryGetValue(d, CFSTR("AVVideoCompressionPropertiesKey"));
	rate = from != NULL && CFGetTypeID(from) == CFDictionaryGetTypeID() ? number_of(from, CFSTR("ExpectedFrameRate")) : 0;
	CFDictionarySetValue(c, CFSTR("AllowFrameReordering"), kCFBooleanFalse);
	CFDictionarySetValue(c, CFSTR("RealTime"), kCFBooleanTrue);
	CFDictionarySetValue(c, CFSTR("ProfileLevel"), CFSTR("H264_High_AutoLevel"));
	set_number(c, CFSTR("AverageBitRate"), CAMERA_FILM_RATE);
	set_number(c, CFSTR("MaxKeyFrameIntervalDuration"), 1);
	set_number(c, CFSTR("ExpectedFrameRate"), rate > 0 ? rate : 30);
	CFDictionarySetValue(m, CFSTR("AVVideoCompressionPropertiesKey"), c);
	CFDictionarySetValue(m, CFSTR("AVVideoCodecKey"), CFSTR("avc1"));
	set_number(m, CFSTR("AVVideoWidthKey"), to_width);
	set_number(m, CFSTR("AVVideoHeightKey"), to_height);
	CFDictionarySetValue(m, CFSTR("AVVideoScalingModeKey"), CFSTR("AVVideoScalingModeResizeAspectFill"));
	CFRelease(c);
	if (!atomic_exchange(&said, true)) {
		say("film: %dx%d asked for: made as H.264, %dx%d", width, height, to_width, to_height);
	}
	return ((id (*)(id, SEL))objc_msgSend)((id)m, sel_registerName("autorelease"));
}

/* the writer's start and stop travel as attachments of a picture */
static bool
marked_in(CMSampleBufferRef sb, CMAttachmentMode mode)
{
	CFDictionaryRef d = CMCopyDictionaryOfAttachments(NULL, sb, mode);
	const CFIndex n = d != NULL ? CFDictionaryGetCount(d) : 0;
	const void *keys[64];
	bool marked = n > 64;

	if (n > 0 && n <= 64) {
		CFDictionaryGetKeysAndValues(d, keys, NULL);
		for (CFIndex i = 0; i < n && !marked; i++) {
			marked = CFGetTypeID(keys[i]) == CFStringGetTypeID() &&
			    (CFStringFind(keys[i], CFSTR("FileWriter"), 0).length > 0 || CFStringFind(keys[i], CFSTR("Recording"), 0).length > 0);
		}
	}
	if (d != NULL) {
		CFRelease(d);
	}
	return marked;
}

/* -[BWVideoCompressorNode renderSampleBuffer:forInput:] */
static void
film_compress(id self, SEL selector, void *sample_buffer, id input)
{
	static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
	static struct camera_film_clock clock;
	static unsigned left_out;
	CMSampleBufferRef sb = sample_buffer;

	if (sb != NULL && CMSampleBufferGetImageBuffer(sb) != NULL) {
		const double offset = CMTimeGetSeconds(CMClockGetTime(CMClockGetHostTimeClock())) -
		    CMTimeGetSeconds(CMSampleBufferGetPresentationTimeStamp(sb));
		const bool marked = marked_in(sb, kCMAttachmentMode_ShouldPropagate) || marked_in(sb, kCMAttachmentMode_ShouldNotPropagate);
		unsigned count = 0;

		pthread_mutex_lock(&lock);
		if (camera_film_leave_out(&clock, offset, marked, hakios_h264_block_encodes())) {
			count = ++left_out;
		}
		pthread_mutex_unlock(&lock);
		if (count != 0) {
			if (count % 60 == 1) {
				say("film: the software encoder falls behind: %u pictures left out so far", count);
			}
			return;
		}
	}
	original_compress(self, selector, sample_buffer, input);
}

/* -[BWAudioSourceNode start:]; camera27.c's own replacement of it was made first and lies under this one */
static BOOL
film_audio_start(id self, SEL selector, id *error)
{
	Ivar fill = class_getInstanceVariable(object_getClass(self), "_silenceFramesFillingDisabled");
	const char *type = fill != NULL ? ivar_getTypeEncoding(fill) : NULL;

	if (type != NULL && type[0] == 'B') {
		*((bool *)(void *)self + ivar_getOffset(fill)) = true;
	} else {
		static _Atomic bool said;

		if (!atomic_exchange(&said, true)) {
			say("film: BWAudioSourceNode has no _silenceFramesFillingDisabled: a jump of the audio's clock is filled with silence");
		}
	}
	return original_audio_start(self, selector, error);
}

static const struct {
	const char *class_name, *selector;
	unsigned arguments;
	char returns;
	IMP replacement;
	IMP *original;
} methods[] = {
	{ "FigCaptureMovieFileRecordingSettings", "videoSettings", 2, '@', (IMP)film_settings, (IMP *)&original_settings },
	{ "BWVideoCompressorNode", "renderSampleBuffer:forInput:", 4, 'v', (IMP)film_compress, (IMP *)&original_compress },
	{ "BWAudioSourceNode", "start:", 3, 'B', (IMP)film_audio_start, (IMP *)&original_audio_start },
};
#define METHODS (sizeof(methods) / sizeof(methods[0]))

void
scioncam_film(bool encoder)
{
	static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
	static bool done[METHODS];

	if (!encoder) {
		return;
	}
	pthread_mutex_lock(&lock);
	for (size_t i = 0; i < METHODS; i++) {
		Class c = done[i] ? Nil : objc_getClass(methods[i].class_name);
		Method m = c != Nil ? class_getInstanceMethod(c, sel_registerName(methods[i].selector)) : NULL;
		char type[8] = "";

		if (c == Nil) {
			continue;
		}
		done[i] = true;
		if (m != NULL) {
			method_getReturnType(m, type, sizeof(type));
		}
		if (m == NULL || method_getNumberOfArguments(m) != methods[i].arguments || type[0] != methods[i].returns) {
			say("film: -[%s %s] is not as on iOS 27.0.1: left alone", methods[i].class_name, methods[i].selector);
			continue;
		}
		*methods[i].original = method_getImplementation(m);
		method_setImplementation(m, methods[i].replacement);
	}
	pthread_mutex_unlock(&lock);
}
