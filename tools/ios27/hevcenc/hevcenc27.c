/*
 * SPDX-License-Identifier: MIT-0
 *
 * tools/ios27/hevcenc/hevcenc27.c: a software HEVC ('hvc1') encoder for iOS 27's VideoToolbox on the Galaxy S9 and the
 * Pixel 10, so that HEIC pictures can be written (CMPhoto, under ImageIO, encodes every HEIC picture with VideoToolbox:
 * PosterBoard's snapshots, chronod's icons). Inserted by the kernel's sweetinject=... (the root's record,
 * steps.d/97-hevc-enc.sh). The boot-arg hevcenc chooses:
 *   2 (or no hevcenc at all)  iOS's own software encoder is registered (register_vcp). This is the one that writes HEIC.
 *   1  the kvazaar encoder below: only for compression sessions made directly. CMPhoto asks for a TILE session (the encoder
 *      class's start, encode and complete for tiles), which this encoder does not have: HEIC writes fail with -12782.
 *   0  nothing.
 *
 * Why there is none: iOS 27's VideoToolbox finds its HEVC encoder in the AVE driver (hardware the S9 does not have); the
 * software HEVC encoder's registration in its media framework does nothing on iOS (it is for other platforms). So no
 * encoder for 'hvc1' is registered, and every HEIC write fails with "encoder not found" (-12782 from CMPhoto).
 *
 * What it is to VideoToolbox: an encoder for 'hvc1' with its own ID ("org.scion.videoencoder.hevc.kvazaar"; the name
 * VideoToolbox gives every encoder registered this way: "Dynamically Registered hvc1 Video Encoder"), registered with
 * VTRegisterVideoEncoderWithInfo, and marked NOT hardware accelerated: it reports to anyone who asks that it is software. A client that requires a
 * hardware encoder still finds none. The pictures come from kvazaar (BSD-3-Clause, built from a pinned commit:
 * hevcenc_core.c), each an IDR picture of HEVC Main, 8 bits, 4:2:0, which is what a HEIC still image is.
 *
 * The private interface (the class layout and the session's functions) was read from iOS 27's VideoToolbox, by
 * disassembly, for names and behaviour only; every private function is looked up by name and when one is missing
 * nothing is registered. docs/ios27/HEVC-ENCODE.md has the phone test.
 */
#include <CoreFoundation/CoreFoundation.h>
#include <CoreMedia/CoreMedia.h>
#include <CoreVideo/CoreVideo.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <math.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "hevcenc_core.h"
#include "scion_bootline.h"

#define ERR_PARAMETER           (-12902)        /* kVTParameterErr */
#define ERR_PROPERTY            (-12900)        /* kVTPropertyNotSupportedErr */
#define ERR_COULD_NOT_FIND      (-12908)        /* kVTCouldNotFindVideoEncoderErr */
#define ERR_ENCODER_FAILED      (-12912)        /* kVTVideoEncoderMalfunctionErr */
#define ERR_PIXEL_FORMAT        (-12905)        /* kVTPixelTransferNotSupportedErr: a picture we cannot read */
#define ENCODER_ID              "org.scion.videoencoder.hevc.kvazaar"
#define FORMAT_GRAY             0x4c303038u     /* 'L008' */

/* VideoToolbox's and CoreMedia's private functions: looked up (hevcenc27_register) */
static CFTypeID (*VTVideoEncoderGetClassID_)(void);
static void *(*VTVideoEncoderGetCMBaseObject_)(void *encoder);
static OSStatus (*VTEncoderSessionSetPixelBufferAttributes_)(void *session, CFDictionaryRef attributes);
static OSStatus (*VTEncoderSessionEmitEncodedFrame_)(void *session, void *frame, OSStatus status, uint32_t infoFlags, CMSampleBufferRef sample);
static OSStatus (*VTRegisterVideoEncoderWithInfo_)(uint32_t codec, CFDictionaryRef info, OSStatus (*create)(uint32_t, CFAllocatorRef, void **));
static OSStatus (*CMDerivedObjectCreate_)(CFAllocatorRef allocator, const void *vtable, CFTypeID classID, void **out);
static void *(*CMBaseObjectGetDerivedStorage_)(void *object);

/*
 * The properties CMPhoto sets on its sessions (iOS 27), by their symbols' names: each must be taken, or CMPhoto gives
 * the picture up. Those that shape the picture are used (quality, colour, profile); the others ask for nothing an
 * all-IDR, one-picture-at-a-time encoder does not already do (or, like the tile and raw ones, for something it never
 * offers: it says it can, and does not), and are taken and kept to no effect.
 */
static const char *const property_names[] = {
	"kVTCompressionPropertyKey_Quality", "kVTCompressionPropertyKey_ProfileLevel",
	"kVTCompressionPropertyKey_YCbCrMatrix", "kVTCompressionPropertyKey_ColorPrimaries",
	"kVTCompressionPropertyKey_TransferFunction",
	"kVTCompressionPropertyKey_MaxKeyFrameInterval", "kVTCompressionPropertyKey_AllowTemporalCompression",
	"kVTCompressionPropertyKey_AllowFrameReordering", "kVTCompressionPropertyKey_RealTime",
	"kVTCompressionPropertyKey_ExpectedFrameRate", "kVTCompressionPropertyKey_TotalByteBudget",
	"kVTCompressionPropertyKey_ChromaLocationTopField", "kVTCompressionPropertyKey_ChromaLocationBottomField",
	"kVTCompressionPropertyKey_SourceFrameCount", "kVTCompressionPropertyKey_Priority",
	"kVTCompressionPropertyKey_QuantizationScalingMatrixPreset", "kVTCompressionPropertyKey_SpatialAdaptiveQPLevel",
	"kVTCompressionPropertyKey_DroppablePFramesOnly", "kVTCompressionPropertyKey_EncodeRawIfPresent",
	"kVTCompressionPropertyKey_AuxiliaryTypeInfo", "kVTCompressionPropertyKey_InputPixelFormat",
	"kVTCompressionPropertyKey_TileEncoderRequirements", "kVTCompressionPropertyKey_ForgetCachedIOSurfaces",
	"kVTCompressionPropertyKey_H264EntropyMode",
};
#define PROPERTIES (sizeof(property_names) / sizeof(property_names[0]))
enum { P_QUALITY, P_PROFILE, P_MATRIX, P_PRIMARIES, P_TRANSFER };
static CFStringRef property_key[PROPERTIES];    /* NULL: not in this VideoToolbox */
static CFDictionaryRef supported;               /* what copySupportedPropertyDictionary answers */
static CFStringRef key_using_hardware;          /* kVTCompressionPropertyKey_UsingHardwareAcceleratedVideoEncoder */

/* the profiles a picture of 8 bits 4:2:0 can be: Main, Main Still, and Monochrome (whose picture is given as Main, with flat chroma) */
static const char *const profile_names[] = {
	"kVTProfileLevel_HEVC_Main_AutoLevel", "kVTProfileLevel_HEVC_MainStill_AutoLevel", "kVTProfileLevel_HEVC_Monochrome_AutoLevel",
};
static CFStringRef profile_ok[3];

struct hevc_encoder {
	void *session;
	int32_t width, height;
	double quality;                 /* 0..1; < 0 until set */
	CFTypeRef matrix, primaries, transfer;
	CMVideoFormatDescriptionRef format;
	uint8_t *sets;                  /* the last VPS, SPS and PPS, one after the other: a new format only when they change */
	size_t sets_bytes;
	int32_t format_width, format_height;
	unsigned n_frames, n_failed;
	double ms;
};

static void say(const char *format, ...) __attribute__((format(printf, 1, 2)));

static void
say(const char *format, ...)
{
	static int console = -1;
	char line[300];
	va_list ap;
	int n = snprintf(line, sizeof(line), "SCIONHEVC[%d]: ", getpid());

	va_start(ap, format);
	n += vsnprintf(line + n, sizeof(line) - (size_t)n, format, ap);
	va_end(ap);
	if (n > (int)sizeof(line) - 2) {
		n = sizeof(line) - 2;
	}
	line[n++] = '\n';
	if (console < 0 && getenv("HEVCENC27_STDERR") == NULL) {
		console = open("/dev/console", O_WRONLY | O_NOCTTY | O_NONBLOCK);
	}
	(void)write(console >= 0 ? console : 2, line, (size_t)n);
}

static struct hevc_encoder *
storage(void *encoder)
{
	return CMBaseObjectGetDerivedStorage_(VTVideoEncoderGetCMBaseObject_(encoder));
}

static double
now_ms(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}

static void
keep(CFTypeRef *slot, CFTypeRef value)
{
	if (value != NULL) {
		CFRetain(value);
	}
	if (*slot != NULL) {
		CFRelease(*slot);
	}
	*slot = value;
}

static int
property_index(CFStringRef key)
{
	for (unsigned i = 0; i < PROPERTIES; i++) {
		if (property_key[i] != NULL && CFEqual(property_key[i], key)) {
			return (int)i;
		}
	}
	return -1;
}

static OSStatus
set_property(void *object, CFStringRef key, CFTypeRef value)
{
	struct hevc_encoder *e = CMBaseObjectGetDerivedStorage_(object);
	int i = key != NULL ? property_index(key) : -1;
	double q;

	switch (i) {
	case -1:
		return ERR_PROPERTY;
	case P_QUALITY:
		if (value == NULL || CFGetTypeID(value) != CFNumberGetTypeID() || !CFNumberGetValue(value, kCFNumberDoubleType, &q) || isnan(q)) {
			return ERR_PARAMETER;
		}
		e->quality = q < 0 ? 0 : q > 1 ? 1 : q;
		return noErr;
	case P_PROFILE:
		for (unsigned p = 0; p < 3; p++) {
			if (value != NULL && profile_ok[p] != NULL && CFEqual(value, profile_ok[p])) {
				return noErr;
			}
		}
		/* 10 bits, 4:2:2, 4:4:4: not this encoder's; said rather than given in 8 bits 4:2:0 */
		return ERR_PROPERTY;
	case P_MATRIX:
		keep(&e->matrix, value);
		return noErr;
	case P_PRIMARIES:
		keep(&e->primaries, value);
		return noErr;
	case P_TRANSFER:
		keep(&e->transfer, value);
		return noErr;
	default:
		return noErr;
	}
}

struct setting {
	void *object;
	OSStatus status;        /* the first refusal */
};

static void
set_one(const void *key, const void *value, void *context)
{
	struct setting *c = context;
	OSStatus s = CFGetTypeID(key) == CFStringGetTypeID() ? set_property(c->object, key, value) : ERR_PROPERTY;

	if (s != noErr && c->status == noErr) {
		c->status = s;
	}
}

static OSStatus
set_properties(void *encoder, CFDictionaryRef properties)
{
	struct setting c = { VTVideoEncoderGetCMBaseObject_(encoder), noErr };

	if (properties != NULL) {
		CFDictionaryApplyFunction(properties, set_one, &c);
	}
	return c.status;
}

static OSStatus
copy_property(void *object, CFStringRef key, CFAllocatorRef allocator, CFTypeRef *out)
{
	(void)object, (void)allocator;
	if (key != NULL && key_using_hardware != NULL && CFEqual(key, key_using_hardware)) {
		*out = kCFBooleanFalse;         /* software, and says so */
		return noErr;
	}
	return ERR_PROPERTY;
}

static OSStatus
start_session(void *encoder, void *session, CMVideoDimensions dimensions, CFTypeRef options)
{
	struct hevc_encoder *e = storage(encoder);
	const int32_t formats[] = { kCVPixelFormatType_420YpCbCr8BiPlanarFullRange, kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange,
		kCVPixelFormatType_420YpCbCr8Planar, kCVPixelFormatType_420YpCbCr8PlanarFullRange, (int32_t)FORMAT_GRAY };
	CFNumberRef numbers[5];
	OSStatus status;

	(void)options;
	if (dimensions.width < 1 || dimensions.height < 1 || dimensions.width > 8192 || dimensions.height > 8192) {
		return ERR_PARAMETER;
	}
	e->session = session;
	e->width = dimensions.width;
	e->height = dimensions.height;
	for (int i = 0; i < 5; i++) {
		numbers[i] = CFNumberCreate(NULL, kCFNumberSInt32Type, &formats[i]);
	}
	CFArrayRef list = CFArrayCreate(NULL, (const void **)numbers, 5, &kCFTypeArrayCallBacks);
	CFDictionaryRef surface = CFDictionaryCreate(NULL, NULL, NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
	const void *keys[] = { kCVPixelBufferPixelFormatTypeKey, kCVPixelBufferIOSurfacePropertiesKey };
	const void *values[] = { list, surface };
	CFDictionaryRef attributes = CFDictionaryCreate(NULL, keys, values, 2, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);

	status = VTEncoderSessionSetPixelBufferAttributes_(session, attributes);
	CFRelease(attributes);
	CFRelease(surface);
	CFRelease(list);
	for (int i = 0; i < 5; i++) {
		CFRelease(numbers[i]);
	}
	return status;
}

/* an H.273 code point for a colour property (VideoToolbox's value, else the picture's), 2 (unspecified) when there is none */
static int
code_point(CFTypeRef property, CVPixelBufferRef image, CFStringRef attachment, int (*lookup)(CFStringRef))
{
	CFTypeRef value = property;
	CFTypeRef owned = NULL;
	int code = 2;

	if (value == NULL) {
		value = owned = CVBufferCopyAttachment(image, attachment, NULL);
	}
	if (value != NULL && CFGetTypeID(value) == CFStringGetTypeID()) {
		code = lookup(value);
		if (code <= 0 || code > 255) {
			code = 2;
		}
	}
	if (owned != NULL) {
		CFRelease(owned);
	}
	return code;
}

/* the extensions of the format: the colour the picture says, and its range */
static CFDictionaryRef
extensions(struct hevc_encoder *e, CVPixelBufferRef image, bool full_range, const struct hevcenc_out *out, int32_t width, int32_t height)
{
	CFMutableDictionaryRef x = CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
	const struct {
		CFTypeRef property;
		CFStringRef attachment, extension;
	} colour[] = {
		{ e->matrix, kCVImageBufferYCbCrMatrixKey, kCMFormatDescriptionExtension_YCbCrMatrix },
		{ e->primaries, kCVImageBufferColorPrimariesKey, kCMFormatDescriptionExtension_ColorPrimaries },
		{ e->transfer, kCVImageBufferTransferFunctionKey, kCMFormatDescriptionExtension_TransferFunction },
	};

	for (int i = 0; i < 3; i++) {
		CFTypeRef value = colour[i].property, owned = NULL;

		if (value == NULL) {
			value = owned = CVBufferCopyAttachment(image, colour[i].attachment, NULL);
		}
		if (value != NULL) {
			CFDictionarySetValue(x, colour[i].extension, value);
		}
		if (owned != NULL) {
			CFRelease(owned);
		}
	}
	CFDictionarySetValue(x, kCMFormatDescriptionExtension_FullRangeVideo, full_range ? kCFBooleanTrue : kCFBooleanFalse);
	if (out->coded_width != width || out->coded_height != height) {
		/*
		 * an odd width or height, which 4:2:0 HEVC cannot code (its crop is in steps of two): the picture is coded a
		 * column or row larger (the edge repeated) and the format's clean aperture says the size it is
		 */
		double w = width, h = height, dx = (width - out->coded_width) / 2.0, dy = (height - out->coded_height) / 2.0;
		CFNumberRef n[4] = { CFNumberCreate(NULL, kCFNumberDoubleType, &w), CFNumberCreate(NULL, kCFNumberDoubleType, &h),
			CFNumberCreate(NULL, kCFNumberDoubleType, &dx), CFNumberCreate(NULL, kCFNumberDoubleType, &dy) };
		const void *keys[] = { kCMFormatDescriptionKey_CleanApertureWidth, kCMFormatDescriptionKey_CleanApertureHeight,
			kCMFormatDescriptionKey_CleanApertureHorizontalOffset, kCMFormatDescriptionKey_CleanApertureVerticalOffset };
		CFDictionaryRef aperture = CFDictionaryCreate(NULL, keys, (const void **)n, 4, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);

		CFDictionarySetValue(x, kCMFormatDescriptionExtension_CleanAperture, aperture);
		CFRelease(aperture);
		for (int i = 0; i < 4; i++) {
			CFRelease(n[i]);
		}
	}
	return x;
}

/* the picture's planes as the encoder takes them; false for a format it does not read */
static bool
map_image(CVPixelBufferRef image, struct hevcenc_image *to, bool *full_range)
{
	OSType f = CVPixelBufferGetPixelFormatType(image);

	memset(to, 0, sizeof(*to));
	switch (f) {
	case kCVPixelFormatType_420YpCbCr8BiPlanarFullRange:
	case kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange:
		to->layout = HEVCENC_NV12;
		*full_range = f == kCVPixelFormatType_420YpCbCr8BiPlanarFullRange;
		break;
	case kCVPixelFormatType_420YpCbCr8Planar:
	case kCVPixelFormatType_420YpCbCr8PlanarFullRange:
		to->layout = HEVCENC_I420;
		*full_range = f == kCVPixelFormatType_420YpCbCr8PlanarFullRange;
		break;
	case FORMAT_GRAY:
		to->layout = HEVCENC_GRAY;
		*full_range = true;
		to->plane[0] = CVPixelBufferGetBaseAddress(image);
		to->stride[0] = CVPixelBufferGetBytesPerRow(image);
		return to->plane[0] != NULL;
	default:
		return false;
	}
	size_t planes = CVPixelBufferGetPlaneCount(image);

	if (planes != (to->layout == HEVCENC_NV12 ? 2u : 3u)) {
		return false;
	}
	for (size_t i = 0; i < planes; i++) {
		to->plane[i] = CVPixelBufferGetBaseAddressOfPlane(image, i);
		to->stride[i] = CVPixelBufferGetBytesPerRowOfPlane(image, i);
		if (to->plane[i] == NULL) {
			return false;
		}
	}
	return true;
}

/* the format for these parameter sets: the last one when they are the same */
static OSStatus
format_for(struct hevc_encoder *e, const struct hevcenc_out *out, CVPixelBufferRef image, bool full_range, int32_t width, int32_t height)
{
	size_t bytes = out->vps_bytes + out->sps_bytes + out->pps_bytes;
	const uint8_t *sets[3] = { out->vps, out->sps, out->pps };
	const size_t sizes[3] = { out->vps_bytes, out->sps_bytes, out->pps_bytes };
	CMVideoFormatDescriptionRef format = NULL;
	uint8_t *copy = malloc(bytes);

	if (copy == NULL) {
		return ERR_ENCODER_FAILED;
	}
	memcpy(copy, out->vps, out->vps_bytes);
	memcpy(copy + out->vps_bytes, out->sps, out->sps_bytes);
	memcpy(copy + out->vps_bytes + out->sps_bytes, out->pps, out->pps_bytes);
	if (e->format != NULL && e->sets_bytes == bytes && memcmp(e->sets, copy, bytes) == 0 && e->format_width == width && e->format_height == height) {
		free(copy);
		return noErr;
	}
	CFDictionaryRef x = extensions(e, image, full_range, out, width, height);
	OSStatus status = CMVideoFormatDescriptionCreateFromHEVCParameterSets(NULL, 3, sets, sizes, 4, x, &format);

	CFRelease(x);
	if (status != noErr) {
		free(copy);
		return status;
	}
	if (e->format != NULL) {
		CFRelease(e->format);
	}
	free(e->sets);
	e->format = format;
	e->sets = copy;
	e->sets_bytes = bytes;
	e->format_width = width;
	e->format_height = height;
	return noErr;
}

static OSStatus
encode_one(struct hevc_encoder *e, CVPixelBufferRef image, CMTime pts, CMTime duration, CMSampleBufferRef *sample)
{
	struct hevcenc_params params;
	struct hevcenc_image planes;
	struct hevcenc_out out;
	CMBlockBufferRef block = NULL;
	char why[160] = "";
	bool full_range = true;
	OSStatus status;

	if (CVPixelBufferLockBaseAddress(image, kCVPixelBufferLock_ReadOnly) != kCVReturnSuccess) {
		return ERR_ENCODER_FAILED;
	}
	if (!map_image(image, &planes, &full_range)) {
		CVPixelBufferUnlockBaseAddress(image, kCVPixelBufferLock_ReadOnly);
		say("a picture of format 0x%08x, which this encoder does not read", (unsigned)CVPixelBufferGetPixelFormatType(image));
		return ERR_PIXEL_FORMAT;
	}
	memset(&params, 0, sizeof(params));
	/* the session's size: VideoToolbox may hand over a picture it has copied into a larger buffer of its pool */
	params.width = (int32_t)CVPixelBufferGetWidth(image);
	params.height = (int32_t)CVPixelBufferGetHeight(image);
	params.width = params.width > e->width ? e->width : params.width;
	params.height = params.height > e->height ? e->height : params.height;
	params.qp = hevcenc_qp_for_quality(e->quality < 0 ? 0.75 : e->quality);
	params.full_range = full_range;
	params.primaries = code_point(e->primaries, image, kCVImageBufferColorPrimariesKey, CVColorPrimariesGetIntegerCodePointForString);
	params.transfer = code_point(e->transfer, image, kCVImageBufferTransferFunctionKey, CVTransferFunctionGetIntegerCodePointForString);
	params.matrix = code_point(e->matrix, image, kCVImageBufferYCbCrMatrixKey, CVYCbCrMatrixGetIntegerCodePointForString);
	params.threads = (long)params.width * params.height >= 256 * 256 ? 4 : 0;
	int failed = hevcenc_encode(&params, &planes, &out, why, sizeof(why));

	CVPixelBufferUnlockBaseAddress(image, kCVPixelBufferLock_ReadOnly);
	if (failed) {
		say("%dx%d not encoded: %s", params.width, params.height, why);
		return ERR_ENCODER_FAILED;
	}
	status = format_for(e, &out, image, full_range, params.width, params.height);
	if (status == noErr) {
		/* the block owns the picture's memory from here (freed with the allocator it was made by: malloc's) */
		status = CMBlockBufferCreateWithMemoryBlock(NULL, out.picture, out.picture_bytes, kCFAllocatorMalloc, NULL, 0, out.picture_bytes, 0, &block);
		if (status == noErr) {
			out.picture = NULL;
		}
	}
	if (status == noErr) {
		CMSampleTimingInfo timing = { duration, pts, kCMTimeInvalid };
		size_t size = CMBlockBufferGetDataLength(block);

		status = CMSampleBufferCreateReady(NULL, block, e->format, 1, 1, &timing, 1, &size, sample);
	}
	if (block != NULL) {
		CFRelease(block);
	}
	hevcenc_out_free(&out);
	return status;
}

static OSStatus
encode_frame(void *encoder, void *frame, CVImageBufferRef image, CMTime pts, CMTime duration, CFDictionaryRef frame_properties, uint32_t *info)
{
	struct hevc_encoder *e = storage(encoder);
	CMSampleBufferRef sample = NULL;
	double began = now_ms();
	OSStatus status;

	(void)frame_properties;         /* every picture is an IDR picture: a forced key frame is what it is anyway */
	if (info != NULL) {
		*info = 0;
	}
	status = image != NULL && CFGetTypeID(image) == CVPixelBufferGetTypeID() ? encode_one(e, image, pts, duration, &sample) : ERR_PARAMETER;
	double ms = now_ms() - began;

	if (status == noErr) {
		e->n_frames++;
		e->ms += ms;
		if (e->n_frames <= 3 || e->n_frames % 100 == 0) {
			say("picture %u: %zux%zu in %.1f ms, %zu bytes (quality %.2f, software)", e->n_frames, CVPixelBufferGetWidth(image),
			    CVPixelBufferGetHeight(image), ms, CMSampleBufferGetTotalSampleSize(sample), e->quality < 0 ? 0.75 : e->quality);
		}
	} else {
		e->n_failed++;
		say("a picture failed: %d", (int)status);
	}
	status = VTEncoderSessionEmitEncodedFrame_(e->session, frame, status, 0, sample);
	if (sample != NULL) {
		CFRelease(sample);
	}
	return status;
}

static OSStatus
complete_frames(void *encoder, CMTime until)
{
	(void)encoder, (void)until;
	return noErr;                   /* nothing is ever held back: each picture is emitted before encodeFrame returns */
}

static OSStatus
copy_supported(void *encoder, CFDictionaryRef *out)
{
	(void)encoder;
	*out = CFRetain(supported);
	return noErr;
}

static OSStatus
prepare(void *encoder)
{
	(void)encoder;
	return noErr;
}

static void
finalize(void *object)
{
	struct hevc_encoder *e = CMBaseObjectGetDerivedStorage_(object);

	if (e->n_frames + e->n_failed > 0) {
		say("a session ends: %u pictures (%.1f ms each), %u failed", e->n_frames, e->n_frames ? e->ms / e->n_frames : 0.0, e->n_failed);
	}
	keep(&e->matrix, NULL);
	keep(&e->primaries, NULL);
	keep(&e->transfer, NULL);
	if (e->format != NULL) {
		CFRelease(e->format);
	}
	free(e->sets);
}

static const struct {
	uint64_t version;
	size_t storage;
	void *equal, *invalidate;
	void (*finalize)(void *);
	void *copy_description;
	OSStatus (*copy_property)(void *, CFStringRef, CFAllocatorRef, CFTypeRef *);
	OSStatus (*set_property)(void *, CFStringRef, CFTypeRef);
	void *barrier, *protocol;
} base_class = { 1, sizeof(struct hevc_encoder), NULL, NULL, finalize, NULL, copy_property, set_property, NULL, NULL };

static const struct {
	uint64_t version;
	OSStatus (*start)(void *, void *, CMVideoDimensions, CFTypeRef);
	OSStatus (*encode)(void *, void *, CVImageBufferRef, CMTime, CMTime, CFDictionaryRef, uint32_t *);
	OSStatus (*complete)(void *, CMTime);
	OSStatus (*copy_supported)(void *, CFDictionaryRef *);
	OSStatus (*set_properties)(void *, CFDictionaryRef);
	void *copy_serializable;
	OSStatus (*prepare)(void *);
	void *later[16];
} encoder_class = { 3, start_session, encode_frame, complete_frames, copy_supported, set_properties, NULL, prepare, { NULL } };

static const struct { void *zero; const void *base, *derived; } vtable = { NULL, &base_class, &encoder_class };

static OSStatus
create(uint32_t codec, CFAllocatorRef allocator, void **out)
{
	void *object = NULL;
	OSStatus status;

	if (codec != 'hvc1') {
		return ERR_COULD_NOT_FIND;
	}
	status = CMDerivedObjectCreate_(allocator, &vtable, VTVideoEncoderGetClassID_(), &object);
	if (status != noErr) {
		return status;
	}
	struct hevc_encoder *e = CMBaseObjectGetDerivedStorage_(object);

	memset(e, 0, sizeof(*e));
	e->quality = -1;
	*out = object;
	return noErr;
}

static CFDictionaryRef
make_supported(void)
{
	CFMutableDictionaryRef all = CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
	const void *keys[] = { CFSTR("ReadWriteStatus") };
	const void *values[] = { CFSTR("ReadWrite") };
	CFDictionaryRef entry = CFDictionaryCreate(NULL, keys, values, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);

	for (unsigned i = 0; i < PROPERTIES; i++) {
		if (property_key[i] != NULL) {
			CFDictionarySetValue(all, property_key[i], entry);
		}
	}
	CFRelease(entry);
	if (key_using_hardware != NULL) {
		values[0] = CFSTR("ReadOnly");
		entry = CFDictionaryCreate(NULL, keys, values, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
		CFDictionarySetValue(all, key_using_hardware, entry);
		CFRelease(entry);
	}
	return all;
}

/* registers the encoder in this process; 0 when it is registered. Exported for the host test (hevcenc27test) */
__attribute__((visibility("default"))) int
hevcenc27_register(void)
{
	void *vt = dlopen("/System/Library/Frameworks/VideoToolbox.framework/VideoToolbox", RTLD_NOW | RTLD_GLOBAL);
	void *cm = dlopen("/System/Library/Frameworks/CoreMedia.framework/CoreMedia", RTLD_NOW | RTLD_GLOBAL);
	CFStringRef *p;

	if (vt == NULL || cm == NULL) {
		say("no VideoToolbox or CoreMedia: nothing registered");
		return -1;
	}
#define LOOK(from, name) (name##_ = dlsym(from, #name))
	if (!LOOK(vt, VTVideoEncoderGetClassID) || !LOOK(vt, VTVideoEncoderGetCMBaseObject) || !LOOK(vt, VTEncoderSessionSetPixelBufferAttributes) ||
	    !LOOK(vt, VTEncoderSessionEmitEncodedFrame) || !LOOK(vt, VTRegisterVideoEncoderWithInfo) || !LOOK(cm, CMDerivedObjectCreate) ||
	    !LOOK(cm, CMBaseObjectGetDerivedStorage)) {
		say("something of VideoToolbox's is not where it was: no HEVC encoder registered, HEIC writes fail as before");
		return -1;
	}
#undef LOOK
	for (unsigned i = 0; i < PROPERTIES; i++) {
		p = dlsym(vt, property_names[i]);
		property_key[i] = p != NULL ? *p : NULL;
	}
	for (unsigned i = 0; i < 3; i++) {
		p = dlsym(vt, profile_names[i]);
		profile_ok[i] = p != NULL ? *p : NULL;
	}
	p = dlsym(vt, "kVTCompressionPropertyKey_UsingHardwareAcceleratedVideoEncoder");
	key_using_hardware = p != NULL ? *p : NULL;
	if (property_key[P_QUALITY] == NULL || property_key[P_PROFILE] == NULL) {
		say("VideoToolbox has no quality or profile property: no HEVC encoder registered");
		return -1;
	}
	supported = make_supported();

	/*
	 * VideoToolbox makes the registration's record itself: the codec, the name ("Dynamically Registered hvc1 Video
	 * Encoder"), a rating of 0, "not for sandboxed encodes"; the encoder's ID is the info's CMClassImplementationID
	 * (without one it is "anon-N"), and what else the info has is kept: here, that it is not hardware.
	 */
	const void *keys[] = { CFSTR("CMClassImplementationID"), CFSTR("VTIsHardwareAccelerated") };
	const void *values[] = { CFSTR(ENCODER_ID), kCFBooleanFalse };
	CFDictionaryRef info = CFDictionaryCreate(NULL, keys, values, 2, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
	OSStatus status = VTRegisterVideoEncoderWithInfo_('hvc1', info, create);

	CFRelease(info);
	say("in %s: a software HEVC encoder (kvazaar) registered for 'hvc1' (%d); it is not hardware and says so", getprogname(), (int)status);
	return status == noErr ? 0 : -1;
}

/*
 * The default: iOS 27's own software HEVC encoder (VCPHEVC.videocodec), whose instance-making function is still exported
 * though its registration does nothing on iOS, registered by that function under its own ID
 * ("com.apple.videotoolbox.videoencoder.hevc.vcp", the ID it has where it is registered: macOS) and as software. Nothing
 * of it is copied or changed. It has the tile functions CMPhoto needs. Under QEMU it wrote chronod's 48 icons (26 Dec).
 * tools/ios27/camera/camera27.c registers it the same way in cameracaptured.
 */
static int
register_vcp(void)
{
	void *codec = dlopen("/System/Library/VideoCodecs/VCPHEVC.videocodec", RTLD_NOW | RTLD_LOCAL);
	void *vt = dlopen("/System/Library/Frameworks/VideoToolbox.framework/VideoToolbox", RTLD_NOW | RTLD_GLOBAL);
	OSStatus (*create_vcp)(uint32_t, CFAllocatorRef, void **) = codec != NULL ? dlsym(codec, "HEVCVideoEncoder_CreateInstance") : NULL;

	VTRegisterVideoEncoderWithInfo_ = vt != NULL ? dlsym(vt, "VTRegisterVideoEncoderWithInfo") : NULL;
	if (create_vcp == NULL || VTRegisterVideoEncoderWithInfo_ == NULL) {
		say("%s: nothing registered, HEIC writes fail", codec == NULL ? "no VCPHEVC.videocodec" : create_vcp == NULL ?
		    "VCPHEVC.videocodec has no HEVCVideoEncoder_CreateInstance" : "no VTRegisterVideoEncoderWithInfo");
		return -1;
	}
	const void *keys[] = { CFSTR("CMClassImplementationID"), CFSTR("VTIsHardwareAccelerated") };
	const void *values[] = { CFSTR("com.apple.videotoolbox.videoencoder.hevc.vcp"), kCFBooleanFalse };
	CFDictionaryRef info = CFDictionaryCreate(NULL, keys, values, 2, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
	OSStatus status = VTRegisterVideoEncoderWithInfo_('hvc1', info, create_vcp);

	CFRelease(info);
	say("in %s: iOS's own software HEVC encoder (VCPHEVC) registered for 'hvc1' (%d)", getprogname(), (int)status);
	return status == noErr ? 0 : -1;
}

__attribute__((constructor))
static void
hevcenc27_init(void)
{
	if (getenv("HEVCENC27_TEST") != NULL) {
		return;                 /* the host test registers by itself */
	}
	switch (scion_boot_arg_number("hevcenc", 2)) {   /* the boot line: userland/src/scion_bootline.h */
	case 1:
		(void)hevcenc27_register();
		break;
	case 2:
		(void)register_vcp();
		break;
	default:
		say("in %s: hevcenc=0: nothing registered", getprogname());
		break;
	}
}
