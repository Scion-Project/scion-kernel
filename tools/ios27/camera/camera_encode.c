/*
 * SPDX-License-Identifier: MIT-0
 *
 * H.264 made by the phone's video block (/dev/hakios-enc: drivers/media/mfc/hakios.mfc_enc_dev.h) as a VideoToolbox encoder,
 * registered in this process: hakios_register_h264_encoder(). One session at a time. When the block is not to be had (a film
 * that is played has its memory, another session is open), `create` says so and VideoToolbox goes on to the software
 * encoder; a size the block does not take is refused at the session's start, to the same end. mfc_enc=0 on the boot line:
 * there is no such device, nothing is registered, and films are made as before.
 *
 * From danstronics' tree (https://github.com/danstronics/ios27-s9plus-exynos, 25 December 2026), where it records 1280x720 on
 * his S9+. The stream's rewriting is in h264_avcc.h. NOT RUN ON A PHONE OF OURS.
 */
#include <CoreFoundation/CoreFoundation.h>
#include <CoreMedia/CoreMedia.h>
#include <CoreVideo/CoreVideo.h>
#include <dlfcn.h>
#include <dispatch/dispatch.h>
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include "camera_encode.h"
#include "h264_avcc.h"
#include "hakios.mfc_enc_dev.h"
#include "hakios.mfc_encode.h"        /* the sizes the block takes */

void hakios_camera_say(const char *format, ...) __attribute__((format(printf, 1, 2)));    /* camera_say.c */
#define say hakios_camera_say

#define NOT_SUPPORTED           (-12900)        /* kVTPropertyNotSupportedErr */
#define COULD_NOT_FIND          (-12908)        /* kVTCouldNotFindVideoEncoderErr */
#define MALFUNCTION             (-12912)        /* kVTVideoEncoderMalfunctionErr */
#define ROOM                    (2u << 20)

static CFTypeID (*GetClassID)(void);
static void *(*GetCMBaseObject)(void *);
static OSStatus (*SetPixelBufferAttributes)(void *, CFDictionaryRef);
static OSStatus (*CreateFormat)(void *, uint32_t, int32_t, int32_t, CFDictionaryRef, CMFormatDescriptionRef *);
static OSStatus (*Emit)(void *, void *, OSStatus, uint32_t, CMSampleBufferRef);
static OSStatus (*DerivedCreate)(CFAllocatorRef, const void *, CFTypeID, void **);
static void *(*DerivedStorage)(void *);

struct enc {
	int fd;
	void *session;
	int32_t width, height;
	bool open, failed;
	CMFormatDescriptionRef format;
	CFMutableDictionaryRef properties;
	uint8_t *stream;
	uint32_t n;
	uint64_t bytes, us;
};

static _Atomic int sessions;            /* objects that hold the block */

bool
hakios_h264_block_encodes(void)
{
	return sessions > 0;
}

static double
number(struct enc *e, CFStringRef key, double otherwise)
{
	CFTypeRef v = CFDictionaryGetValue(e->properties, key);
	double d = 0;

	return v != NULL && CFGetTypeID(v) == CFNumberGetTypeID() && CFNumberGetValue(v, kCFNumberDoubleType, &d) && d > 0 ? d : otherwise;
}

static uint32_t
bitrate(struct enc *e)
{
	double b = number(e, CFSTR("AverageBitRate"), (double)e->width * e->height * 10);

	return b < 100000 ? 100000 : b > 60000000 ? 60000000 : (uint32_t)b;
}

static uint32_t
colour(CVPixelBufferRef pb, CFStringRef key, const char *const *names, const uint8_t *codes, unsigned n, uint32_t otherwise)
{
	CFTypeRef v = CVBufferCopyAttachment(pb, key, NULL);
	char text[64] = "";

	if (v != NULL) {
		if (CFGetTypeID(v) == CFStringGetTypeID()) {
			CFStringGetCString(v, text, sizeof(text), kCFStringEncodingUTF8);
		}
		CFRelease(v);
	}
	for (unsigned i = 0; i < n; i++) {
		if (strcmp(text, names[i]) == 0) {
			return codes[i];
		}
	}
	return otherwise;
}

/* the block's session, at the first picture: its range and colours go into the stream's header */
static OSStatus
start_block(struct enc *e, CVPixelBufferRef pb)
{
	static const char *const pn[] = { "ITU_R_709_2", "P3_D65", "SMPTE_C", "EBU_3213", "ITU_R_2020" };
	static const uint8_t pc[] = { 1, 12, 6, 5, 9 };
	static const char *const mn[] = { "ITU_R_709_2", "ITU_R_601_4", "ITU_R_2020" };
	static const uint8_t mc[] = { 1, 6, 9 };
	uint8_t header[256], avcc[300];
	uint32_t n;
	bool full = CVPixelBufferGetPixelFormatType(pb) == kCVPixelFormatType_420YpCbCr8BiPlanarFullRange;
	CFTypeRef level = CFDictionaryGetValue(e->properties, CFSTR("ProfileLevel"));
	double fps = number(e, CFSTR("ExpectedFrameRate"), 30), seconds = number(e, CFSTR("MaxKeyFrameIntervalDuration"), 2);
	double gop = number(e, CFSTR("MaxKeyFrameInterval"), 600);
	struct hakios_enc_open o = {
		.width = (uint32_t)e->width, .height = (uint32_t)e->height, .bitrate = bitrate(e),
		.profile = 2, .header = (uint64_t)(uintptr_t)header,
		.signal = 1u << 31 | (uint32_t)full << 25 | 1u << 24 | colour(pb, kCVImageBufferColorPrimariesKey, pn, pc, 5, 1) << 16 | 1u << 8 |
		    colour(pb, kCVImageBufferYCbCrMatrixKey, mn, mc, 3, 1),
	};

	o.fps = fps < 1 ? 1 : fps > 240 ? 240 : (uint32_t)(fps + 0.5);
	gop = gop < seconds * o.fps ? gop : seconds * o.fps;
	o.gop = gop < 1 ? 1 : gop > 600 ? 600 : (uint32_t)gop;
	if (level != NULL && CFGetTypeID(level) == CFStringGetTypeID()) {
		o.profile = CFStringHasPrefix(level, CFSTR("H264_Baseline")) ? 0 : CFStringHasPrefix(level, CFSTR("H264_Main")) ? 1 : 2;
	}
	if (ioctl(e->fd, HAKIOS_ENC_OPEN, &o) != 0) {
		say("encoder: %dx%d: the block does not start: %s", e->width, e->height, strerror(errno));
		return MALFUNCTION;
	}
	e->open = true;
	n = o.header_bytes <= sizeof(header) ? h264_avcc(header, o.header_bytes, avcc, sizeof(avcc)) : 0;
	if (n == 0) {
		say("encoder: no parameter sets in the header of %u bytes", o.header_bytes);
		return MALFUNCTION;
	}
	CFDataRef data = CFDataCreate(NULL, avcc, n);
	const void *ak[] = { CFSTR("avcC") }, *av[] = { data };
	CFDictionaryRef atoms = CFDictionaryCreate(NULL, ak, av, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
	const void *xk[] = { CFSTR("SampleDescriptionExtensionAtoms"), CFSTR("FullRangeVideo") }, *xv[] = { atoms, full ? kCFBooleanTrue : kCFBooleanFalse };
	CFDictionaryRef extensions = CFDictionaryCreate(NULL, xk, xv, 2, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
	OSStatus status = CreateFormat(e->session, 'avc1', e->width, e->height, extensions, &e->format);

	CFRelease(extensions);
	CFRelease(atoms);
	CFRelease(data);
	say("encoder: %dx%d, %u pictures and %u bits a second, a key picture every %u, profile %u, %s range: format %d", e->width, e->height, o.fps, o.bitrate,
	    o.gop, o.profile, full ? "full" : "video", (int)status);
	return status;
}

static OSStatus
start_session(void *encoder, void *session, CMVideoDimensions size)
{
	struct enc *e = DerivedStorage(GetCMBaseObject(encoder));
	int32_t width = size.width, height = size.height;

	if (!(width > 0 && height > 0 && mfc_encode_size_taken((uint32_t)width, (uint32_t)height))) {
		say("encoder: %dx%d is no size for the block", width, height);
		return COULD_NOT_FIND;
	}
	int32_t formats[] = { kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange, kCVPixelFormatType_420YpCbCr8BiPlanarFullRange };
	CFNumberRef a = CFNumberCreate(NULL, kCFNumberSInt32Type, &formats[0]), b = CFNumberCreate(NULL, kCFNumberSInt32Type, &formats[1]);
	CFNumberRef w = CFNumberCreate(NULL, kCFNumberSInt32Type, &width), h = CFNumberCreate(NULL, kCFNumberSInt32Type, &height);
	const void *both[] = { a, b };
	CFArrayRef list = CFArrayCreate(NULL, both, 2, &kCFTypeArrayCallBacks);
	CFDictionaryRef none = CFDictionaryCreate(NULL, NULL, NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
	const void *keys[] = { kCVPixelBufferPixelFormatTypeKey, kCVPixelBufferWidthKey, kCVPixelBufferHeightKey, kCVPixelBufferIOSurfacePropertiesKey };
	const void *values[] = { list, w, h, none };
	CFDictionaryRef attributes = CFDictionaryCreate(NULL, keys, values, 4, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
	OSStatus status = SetPixelBufferAttributes(session, attributes);

	e->session = session;
	e->width = width;
	e->height = height;
	CFRelease(attributes);
	CFRelease(none);
	CFRelease(list);
	CFRelease(a);
	CFRelease(b);
	CFRelease(w);
	CFRelease(h);
	say("encoder: session %dx%d: attributes %d", width, height, (int)status);
	return status;
}

static OSStatus
encode_frame(void *encoder, void *frame, CVPixelBufferRef pb, CMTime pts, CMTime duration, CFDictionaryRef options, uint32_t *info)
{
	struct enc *e = DerivedStorage(GetCMBaseObject(encoder));
	CFTypeRef force = options != NULL ? CFDictionaryGetValue(options, CFSTR("ForceKeyFrame")) : NULL;
	struct hakios_enc_frame f = { .force_idr = force == kCFBooleanTrue, .room = ROOM, .bitrate = bitrate(e) };
	OSStatus status = noErr;

	if (info != NULL) {
		*info = 0;
	}
	if (e->failed) {
		return MALFUNCTION;
	}
	if (e->stream == NULL && (e->stream = malloc(ROOM * 2)) == NULL) {
		return MALFUNCTION;
	}
	if (!e->open && (status = start_block(e, pb)) != noErr) {
		e->failed = true;
		return status;
	}
	if (CVPixelBufferLockBaseAddress(pb, kCVPixelBufferLock_ReadOnly) != kCVReturnSuccess) {
		return MALFUNCTION;
	}
	f.y = (uint64_t)(uintptr_t)CVPixelBufferGetBaseAddressOfPlane(pb, 0);
	f.uv = (uint64_t)(uintptr_t)CVPixelBufferGetBaseAddressOfPlane(pb, 1);
	f.y_stride = (uint32_t)CVPixelBufferGetBytesPerRowOfPlane(pb, 0);
	f.uv_stride = (uint32_t)CVPixelBufferGetBytesPerRowOfPlane(pb, 1);
	f.out = (uint64_t)(uintptr_t)e->stream;
	int r = ioctl(e->fd, HAKIOS_ENC_FRAME, &f), error = errno;

	CVPixelBufferUnlockBaseAddress(pb, kCVPixelBufferLock_ReadOnly);
	if (r != 0) {
		say("encoder: picture %u: %s", e->n, strerror(error));
		e->failed = error == EIO || error == ENXIO;
		return MALFUNCTION;
	}
	/* start codes to lengths, in the second half of the buffer */
	uint8_t *out = e->stream + ROOM;
	const uint32_t n = h264_with_lengths(e->stream, f.bytes <= ROOM ? f.bytes : 0, out, ROOM);

	if (n == 0 || f.type == 0 || f.type == 4) {
		return Emit(e->session, frame, noErr, 1u << 1, NULL);   /* kVTEncodeInfo_FrameDropped */
	}
	CMBlockBufferRef block = NULL;
	CMSampleBufferRef sample = NULL;
	CMSampleTimingInfo timing = { duration, pts, kCMTimeInvalid };
	size_t size = n;

	status = CMBlockBufferCreateWithMemoryBlock(NULL, NULL, n, NULL, NULL, 0, n, kCMBlockBufferAssureMemoryNowFlag, &block);
	if (status == noErr) {
		status = CMBlockBufferReplaceDataBytes(out, block, 0, n);
	}
	if (status == noErr) {
		status = CMSampleBufferCreate(NULL, block, true, NULL, NULL, e->format, 1, 1, &timing, 1, &size, &sample);
	}
	if (block != NULL) {
		CFRelease(block);
	}
	if (status != noErr) {
		return status;
	}
	if (f.type != 1) {
		CFArrayRef list = CMSampleBufferGetSampleAttachmentsArray(sample, true);

		if (list != NULL && CFArrayGetCount(list) > 0) {
			CFMutableDictionaryRef d = (CFMutableDictionaryRef)CFArrayGetValueAtIndex(list, 0);

			CFDictionarySetValue(d, kCMSampleAttachmentKey_NotSync, kCFBooleanTrue);
			CFDictionarySetValue(d, kCMSampleAttachmentKey_DependsOnOthers, kCFBooleanTrue);
		}
	}
	e->n++;
	e->bytes += n;
	e->us += f.us_copy + f.us_block;
	status = Emit(e->session, frame, noErr, 0, sample);
	CFRelease(sample);
	return status;
}

static OSStatus
complete_frames(void *encoder, CMTime until)
{
	(void)encoder, (void)until;
	return noErr;           /* each picture has come out by the time encode_frame returns */
}

static const char *const known[] = {
	"AverageBitRate", "ExpectedFrameRate", "MaxKeyFrameInterval", "MaxKeyFrameIntervalDuration", "ProfileLevel", "RealTime",
	"AllowFrameReordering", "AllowTemporalCompression", "AllowOpenGOP", "H264EntropyMode", "DataRateLimits", "Quality", "MaxFrameDelayCount",
	"ColorPrimaries", "TransferFunction", "YCbCrMatrix", "PrioritizeEncodingSpeedOverQuality", "MaximizePowerEfficiency", "SourceFrameCount",
	"BaseLayerFrameRate", "ExpectedDuration",
};

static CFDictionaryRef
supported(void)
{
	static CFDictionaryRef all;
	static dispatch_once_t once;

	dispatch_once(&once, ^{
		CFMutableDictionaryRef m = CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
		const void *k[] = { CFSTR("ReadWriteStatus") }, *v[] = { CFSTR("ReadWrite") };
		CFDictionaryRef one = CFDictionaryCreate(NULL, k, v, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);

		for (unsigned i = 0; i < sizeof(known) / sizeof(known[0]); i++) {
			CFStringRef s = CFStringCreateWithCString(NULL, known[i], kCFStringEncodingUTF8);

			CFDictionarySetValue(m, s, one);
			CFRelease(s);
		}
		CFRelease(one);
		all = m;
	});
	return all;
}

static OSStatus
copy_supported(void *encoder, CFDictionaryRef *out)
{
	(void)encoder;
	*out = CFRetain(supported());
	return noErr;
}

static OSStatus
copy_property(void *object, CFStringRef key, CFAllocatorRef allocator, void *out)
{
	struct enc *e = DerivedStorage(object);
	CFTypeRef v = CFDictionaryGetValue(e->properties, key);

	(void)allocator;
	if (v == NULL && CFEqual(key, CFSTR("UsingHardwareAcceleratedVideoEncoder"))) {
		v = kCFBooleanTrue;
	}
	*(CFTypeRef *)out = v != NULL ? CFRetain(v) : NULL;
	return v != NULL || CFDictionaryContainsKey(supported(), key) ? noErr : NOT_SUPPORTED;
}

static OSStatus
set_property(void *object, CFStringRef key, CFTypeRef value)
{
	struct enc *e = DerivedStorage(object);

	if (!CFDictionaryContainsKey(supported(), key)) {
		return NOT_SUPPORTED;
	}
	if (value != NULL) {
		CFDictionarySetValue(e->properties, key, value);
	} else {
		CFDictionaryRemoveValue(e->properties, key);
	}
	return noErr;
}

static OSStatus
invalidate(void *object)
{
	struct enc *e = DerivedStorage(object);

	if (e->fd >= 0) {
		if (e->n != 0) {
			say("encoder: the session ends: %u pictures, %llu bytes, %llu us each", e->n, e->bytes, e->us / e->n);
		}
		close(e->fd);
		e->fd = -1;
		sessions--;
		e->failed = true;
	}
	return noErr;
}

static void
finalize(void *object)
{
	struct enc *e = DerivedStorage(object);

	invalidate(object);
	if (e->format != NULL) {
		CFRelease(e->format);
	}
	if (e->properties != NULL) {
		CFRelease(e->properties);
	}
	free(e->stream);
}

static CFStringRef
describe(void *object)
{
	return CFStringCreateWithFormat(NULL, NULL, CFSTR("<Exynos H.264 encoder %p>"), object);
}

static const struct {
	uint64_t version;
	size_t storage;
	void *equal;
	OSStatus (*invalidate)(void *);
	void (*finalize)(void *);
	CFStringRef (*describe)(void *);
	OSStatus (*copy_property)(void *, CFStringRef, CFAllocatorRef, void *);
	OSStatus (*set_property)(void *, CFStringRef, CFTypeRef);
	void *barrier, *protocol;
} base_class = { 1, sizeof(struct enc), NULL, invalidate, finalize, describe, copy_property, set_property, NULL, NULL };

static const struct {
	uint64_t version;
	OSStatus (*start)(void *, void *, CMVideoDimensions);
	OSStatus (*encode)(void *, void *, CVPixelBufferRef, CMTime, CMTime, CFDictionaryRef, uint32_t *);
	OSStatus (*complete)(void *, CMTime);
	OSStatus (*copy_supported)(void *, CFDictionaryRef *);
	void *later[12];
} encoder_class = { 1, start_session, encode_frame, complete_frames, copy_supported, { NULL } };

static const struct { void *zero; const void *base, *derived; } vtable = { NULL, &base_class, &encoder_class };

static OSStatus
create(uint32_t codec, CFAllocatorRef allocator, void **out)
{
	void *object = NULL;
	OSStatus status;
	int fd = codec == 'avc1' ? open(HAKIOS_ENC_DEV, O_RDWR | O_CLOEXEC) : -1;

	if (fd < 0) {
		say("encoder: no block for an encoder: %s", strerror(errno));
		return COULD_NOT_FIND;
	}
	status = DerivedCreate(allocator, &vtable, GetClassID(), &object);
	if (status != noErr) {
		close(fd);
		return status;
	}
	struct enc *e = DerivedStorage(object);

	memset(e, 0, sizeof(*e));
	e->fd = fd;
	sessions++;
	e->properties = CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
	*out = object;
	return noErr;
}

/* true: the kernel has the block's encoder (mfc_enc is not 0) and VideoToolbox knows of it */
bool
hakios_register_h264_encoder(void)
{
	void *vt = dlopen("/System/Library/Frameworks/VideoToolbox.framework/VideoToolbox", RTLD_NOW | RTLD_GLOBAL);
	void *cm = dlopen("/System/Library/Frameworks/CoreMedia.framework/CoreMedia", RTLD_NOW | RTLD_GLOBAL);
	int (*add)(uint32_t, CFDictionaryRef, void *);

	if (access(HAKIOS_ENC_DEV, F_OK) != 0 || vt == NULL || cm == NULL) {
		return false;
	}
	GetClassID = dlsym(vt, "VTVideoEncoderGetClassID");
	GetCMBaseObject = dlsym(vt, "VTVideoEncoderGetCMBaseObject");
	SetPixelBufferAttributes = dlsym(vt, "VTEncoderSessionSetPixelBufferAttributes");
	CreateFormat = dlsym(vt, "VTEncoderSessionCreateVideoFormatDescription");
	Emit = dlsym(vt, "VTEncoderSessionEmitEncodedFrame");
	DerivedCreate = dlsym(cm, "CMDerivedObjectCreate");
	DerivedStorage = dlsym(cm, "CMBaseObjectGetDerivedStorage");
	add = dlsym(vt, "VTRegisterVideoEncoderWithInfo");
	if (GetClassID == NULL || GetCMBaseObject == NULL || SetPixelBufferAttributes == NULL || CreateFormat == NULL || Emit == NULL ||
	    DerivedCreate == NULL || DerivedStorage == NULL || add == NULL) {
		say("encoder: something of VideoToolbox's is not where it was: no hardware encoder");
		return false;
	}
	CFMutableDictionaryRef info = CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
	const struct { const char *key; CFTypeRef value; } entries[] = {
		{ "kVTVideoEncoderList_EncoderID", CFSTR("org.scion.videoencoder.avc.exynos-mfc") },
		{ "kVTVideoEncoderList_EncoderName", CFSTR("H.264 (Exynos MFC)") },
		{ "kVTVideoEncoderList_IsHardwareAccelerated", kCFBooleanTrue },
	};
	int rating = 1000;
	CFNumberRef r = CFNumberCreate(NULL, kCFNumberIntType, &rating);
	CFStringRef *k;

	for (unsigned i = 0; i < 3; i++) {
		if ((k = dlsym(vt, entries[i].key)) != NULL) {
			CFDictionarySetValue(info, *k, entries[i].value);
		}
	}
	if ((k = dlsym(vt, "kVTVideoEncoder_Rating")) != NULL) {
		CFDictionarySetValue(info, *k, r);
	}
	int status = add('avc1', info, (void *)create);

	CFRelease(r);
	CFRelease(info);
	say("encoder: the Exynos block's H.264 encoder registered (%d)", status);
	return status == 0;
}
