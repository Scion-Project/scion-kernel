/*
 * SPDX-License-Identifier: MIT-0
 *
 * tools/ios27/hevcenc/hevcenc27test.c: the encoder library's test on a Mac (macOS 27's VideoToolbox has the class layout
 * iOS 27's has): hevcenc27test LIBRARY FFMPEG SCRATCHDIR. It loads the library, registers its encoder in this process,
 * and drives it the way CMPhoto does: a compression session for 'hvc1' that names the encoder, CMPhoto's properties set
 * all at once, pictures in, each picture's sample checked (one IDR picture, the format's three parameter sets) and
 * decoded back with ffmpeg against a bar. Exit 0 when every check passes.
 */
#include <CoreFoundation/CoreFoundation.h>
#include <CoreMedia/CoreMedia.h>
#include <CoreVideo/CoreVideo.h>
#include <VideoToolbox/VideoToolbox.h>
#include <dlfcn.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static int checks, failures;

#define CHECK(cond, ...) do { checks++; if (!(cond)) { failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static const char *ffmpeg, *scratch;
static CMSampleBufferRef got;
static OSStatus got_status;
static int got_count;

static void
output(void *ref, void *frame, OSStatus status, VTEncodeInfoFlags flags, CMSampleBufferRef sample)
{
	(void)ref, (void)frame, (void)flags;
	got_count++;
	got_status = status;
	if (got != NULL) {
		CFRelease(got);
	}
	got = sample != NULL ? (CMSampleBufferRef)CFRetain(sample) : NULL;
}

static uint8_t
pattern(int x, int y, int plane)
{
	double v = plane == 0 ? 128 + 60 * sin(x / 9.0) * cos(y / 13.0) + 40 * sin((x + y) / 31.0)
			      : 128 + (plane == 1 ? 50 : -45) * sin((x * 2 - y) / 17.0);

	return (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
}

static CVPixelBufferRef
picture(int w, int h, OSType format)
{
	CVPixelBufferRef image = NULL;
	CFDictionaryRef surface = CFDictionaryCreate(NULL, NULL, NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
	const void *keys[] = { kCVPixelBufferIOSurfacePropertiesKey };
	const void *values[] = { surface };
	CFDictionaryRef attributes = CFDictionaryCreate(NULL, keys, values, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);

	if (CVPixelBufferCreate(NULL, (size_t)w, (size_t)h, format, attributes, &image) != kCVReturnSuccess) {
		image = NULL;
	}
	CFRelease(attributes);
	CFRelease(surface);
	if (image == NULL) {
		return NULL;
	}
	CVPixelBufferLockBaseAddress(image, 0);
	if (format == kCVPixelFormatType_32BGRA) {
		uint8_t *p = CVPixelBufferGetBaseAddress(image);
		size_t stride = CVPixelBufferGetBytesPerRow(image);

		for (int y = 0; y < h; y++) {
			for (int x = 0; x < w; x++) {
				uint8_t *q = p + y * stride + x * 4;

				q[0] = pattern(x, y, 1), q[1] = pattern(x, y, 0), q[2] = pattern(x, y, 2), q[3] = 255;
			}
		}
	} else {
		uint8_t *luma = CVPixelBufferGetBaseAddressOfPlane(image, 0);
		uint8_t *chroma = CVPixelBufferGetBaseAddressOfPlane(image, 1);
		size_t ls = CVPixelBufferGetBytesPerRowOfPlane(image, 0), cs = CVPixelBufferGetBytesPerRowOfPlane(image, 1);

		for (int y = 0; y < h; y++) {
			for (int x = 0; x < w; x++) {
				luma[y * ls + x] = pattern(x, y, 0);
			}
		}
		for (int y = 0; y < (h + 1) / 2; y++) {
			for (int x = 0; x < (w + 1) / 2; x++) {
				chroma[y * cs + 2 * x] = pattern(2 * x, 2 * y, 1);
				chroma[y * cs + 2 * x + 1] = pattern(2 * x, 2 * y, 2);
			}
		}
	}
	CVPixelBufferUnlockBaseAddress(image, 0);
	CVBufferSetAttachment(image, kCVImageBufferColorPrimariesKey, kCVImageBufferColorPrimaries_ITU_R_709_2, kCVAttachmentMode_ShouldPropagate);
	CVBufferSetAttachment(image, kCVImageBufferTransferFunctionKey, kCVImageBufferTransferFunction_ITU_R_709_2, kCVAttachmentMode_ShouldPropagate);
	CVBufferSetAttachment(image, kCVImageBufferYCbCrMatrixKey, kCVImageBufferYCbCrMatrix_ITU_R_709_2, kCVAttachmentMode_ShouldPropagate);
	return image;
}

static VTCompressionSessionRef
session_for(int w, int h, CFStringRef encoder_id)
{
	VTCompressionSessionRef session = NULL;
	const void *keys[] = { kVTVideoEncoderSpecification_EncoderID };
	const void *values[] = { encoder_id };
	CFDictionaryRef spec = CFDictionaryCreate(NULL, keys, values, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
	OSStatus status = VTCompressionSessionCreate(NULL, w, h, kCMVideoCodecType_HEVC, spec, NULL, NULL, output, NULL, &session);

	CFRelease(spec);
	CHECK(status == noErr && session != NULL, "%dx%d: no session for our encoder: %d", w, h, (int)status);
	return status == noErr ? session : NULL;
}

/* CMPhoto's property set (its values for a still picture), every key looked up by its symbol's name */
static OSStatus
set_like_cmphoto(VTCompressionSessionRef session, double quality, const char *profile)
{
	void *vt = dlopen("/System/Library/Frameworks/VideoToolbox.framework/VideoToolbox", RTLD_NOW);
	CFMutableDictionaryRef all = CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
	int zero = 0, one = 1;
	CFNumberRef n0 = CFNumberCreate(NULL, kCFNumberIntType, &zero), n1 = CFNumberCreate(NULL, kCFNumberIntType, &one);
	CFNumberRef q = CFNumberCreate(NULL, kCFNumberDoubleType, &quality);
	const struct {
		const char *name;
		CFTypeRef value;
	} set[] = {
		{ "kVTCompressionPropertyKey_Quality", q }, { "kVTCompressionPropertyKey_ProfileLevel", NULL },
		{ "kVTCompressionPropertyKey_MaxKeyFrameInterval", n1 }, { "kVTCompressionPropertyKey_AllowTemporalCompression", kCFBooleanFalse },
		{ "kVTCompressionPropertyKey_AllowFrameReordering", kCFBooleanFalse }, { "kVTCompressionPropertyKey_RealTime", kCFBooleanFalse },
		{ "kVTCompressionPropertyKey_ExpectedFrameRate", n1 }, { "kVTCompressionPropertyKey_SourceFrameCount", n1 },
		{ "kVTCompressionPropertyKey_YCbCrMatrix", kCVImageBufferYCbCrMatrix_ITU_R_709_2 },
		{ "kVTCompressionPropertyKey_ColorPrimaries", kCVImageBufferColorPrimaries_ITU_R_709_2 },
		{ "kVTCompressionPropertyKey_TransferFunction", kCVImageBufferTransferFunction_ITU_R_709_2 },
		{ "kVTCompressionPropertyKey_Priority", n0 }, { "kVTCompressionPropertyKey_SpatialAdaptiveQPLevel", n0 },
		{ "kVTCompressionPropertyKey_DroppablePFramesOnly", kCFBooleanFalse },
		{ "kVTCompressionPropertyKey_EncodeRawIfPresent", kCFBooleanFalse },
		{ "kVTCompressionPropertyKey_ForgetCachedIOSurfaces", kCFBooleanTrue },
	};
	CFStringRef *profile_value = dlsym(vt, profile);

	for (size_t i = 0; i < sizeof(set) / sizeof(set[0]); i++) {
		CFStringRef *key = dlsym(vt, set[i].name);
		CFTypeRef value = i == 1 ? (profile_value != NULL ? *profile_value : NULL) : set[i].value;

		if (key != NULL && value != NULL) {
			CFDictionarySetValue(all, *key, value);
		}
	}
	OSStatus status = VTSessionSetProperties(session, all);

	CFRelease(all), CFRelease(n0), CFRelease(n1), CFRelease(q);
	return status;
}

static double
psnr(const uint8_t *a, const uint8_t *b, size_t n)
{
	double e = 0;

	for (size_t i = 0; i < n; i++) {
		double d = (double)a[i] - b[i];

		e += d * d;
	}
	return e == 0 ? 99.0 : 10 * log10(255.0 * 255.0 / (e / n));
}

/* the sample as an Annex B stream (the format's parameter sets, then the picture), decoded by ffmpeg; PSNR of Y and of U, V */
static void
decode_and_compare(const char *name, CMSampleBufferRef sample, int w, int h, double bar_y, double bar_c)
{
	CMFormatDescriptionRef format = CMSampleBufferGetFormatDescription(sample);
	size_t count = 0;
	int length_size = 0;
	char path[512], out[512], command[1400];

	CHECK(CMFormatDescriptionGetMediaSubType(format) == kCMVideoCodecType_HEVC, "%s: the format is not 'hvc1'", name);
	CMVideoDimensions d = CMVideoFormatDescriptionGetDimensions(format);
	int cw2 = (w + 1) & ~1, ch2 = (h + 1) & ~1;     /* 4:2:0 codes even sizes; an odd one is cropped by the clean aperture */
	CHECK(d.width == cw2 && d.height == ch2, "%s: the format is %dx%d, wanted %dx%d", name, d.width, d.height, cw2, ch2);
	CGRect clean = CMVideoFormatDescriptionGetCleanAperture(format, true);
	CHECK(clean.origin.x == 0 && clean.origin.y == 0 && clean.size.width == w && clean.size.height == h, "%s: the clean aperture is %gx%g at %g,%g",
	    name, clean.size.width, clean.size.height, clean.origin.x, clean.origin.y);
	OSStatus status = CMVideoFormatDescriptionGetHEVCParameterSetAtIndex(format, 0, NULL, NULL, &count, &length_size);
	CHECK(status == noErr && count == 3 && length_size == 4, "%s: %d, %zu parameter sets with %d-byte lengths", name, (int)status, count, length_size);
	CFBooleanRef full = CMFormatDescriptionGetExtension(format, kCMFormatDescriptionExtension_FullRangeVideo);
	CHECK(full == kCFBooleanTrue, "%s: the format does not say full range", name);
	CFTypeRef primaries = CMFormatDescriptionGetExtension(format, kCMFormatDescriptionExtension_ColorPrimaries);
	CHECK(primaries != NULL && CFEqual(primaries, kCVImageBufferColorPrimaries_ITU_R_709_2), "%s: the format's primaries are not 709 as set", name);
	CFArrayRef attachments = CMSampleBufferGetSampleAttachmentsArray(sample, false);
	CFDictionaryRef a0 = attachments != NULL && CFArrayGetCount(attachments) > 0 ? CFArrayGetValueAtIndex(attachments, 0) : NULL;
	CHECK(a0 == NULL || CFDictionaryGetValue(a0, kCMSampleAttachmentKey_NotSync) != kCFBooleanTrue, "%s: the picture is not a sync sample", name);

	snprintf(path, sizeof(path), "%s/%s.hevc", scratch, name);
	snprintf(out, sizeof(out), "%s/%s.yuv", scratch, name);
	FILE *f = fopen(path, "wb");
	static const uint8_t start[4] = { 0, 0, 0, 1 };

	for (size_t i = 0; f != NULL && i < count; i++) {
		const uint8_t *set;
		size_t bytes;

		CMVideoFormatDescriptionGetHEVCParameterSetAtIndex(format, i, &set, &bytes, NULL, NULL);
		fwrite(start, 1, 4, f), fwrite(set, 1, bytes, f);
	}
	CMBlockBufferRef block = CMSampleBufferGetDataBuffer(sample);
	size_t total = CMBlockBufferGetDataLength(block);
	uint8_t *data = malloc(total);
	int units = 0, idr = 0;

	CMBlockBufferCopyDataBytes(block, 0, total, data);
	for (size_t at = 0; at + 4 <= total;) {
		size_t n = (size_t)data[at] << 24 | (size_t)data[at + 1] << 16 | (size_t)data[at + 2] << 8 | data[at + 3];

		if (n == 0 || at + 4 + n > total) {
			units = -1000;
			break;
		}
		int type = (data[at + 4] >> 1) & 0x3f;

		units++;
		idr += type == 19 || type == 20;
		if (f != NULL) {
			fwrite(start, 1, 4, f), fwrite(data + at + 4, 1, n, f);
		}
		at += 4 + n;
	}
	CHECK(units > 0 && idr == units, "%s: %d units, %d of them IDR slices", name, units, idr);
	free(data);
	if (f != NULL) {
		fclose(f);
	}
	/* the decoder's own planes: no -pix_fmt, with which ffmpeg 6 rescales a full-range (yuvj420p) picture to video range */
	snprintf(command, sizeof(command), "%s -v error -y -i %s -f rawvideo %s", ffmpeg, path, out);
	CHECK(system(command) == 0, "%s: ffmpeg could not decode it", name);

	/* ffmpeg's picture is the coded one, cropped to even; ours is compared with its top-left w x h */
	size_t cw = (size_t)(w + 1) / 2, ch = (size_t)(h + 1) / 2, ysize = (size_t)w * h;
	size_t coded = (size_t)cw2 * ch2 + 2 * cw * ch;
	uint8_t *whole = malloc(coded), *dec = malloc(ysize + 2 * cw * ch), *ref = malloc(ysize + 2 * cw * ch);
	FILE *g = fopen(out, "rb");
	size_t read = g != NULL ? fread(whole, 1, coded, g) : 0;

	if (g != NULL) {
		fclose(g);
	}
	CHECK(read == coded, "%s: ffmpeg gave %zu bytes, wanted %zu", name, read, coded);
	for (int y = 0; y < h; y++) {
		memcpy(dec + (size_t)y * w, whole + (size_t)y * cw2, (size_t)w);
	}
	memcpy(dec + ysize, whole + (size_t)cw2 * ch2, 2 * cw * ch);
	free(whole);
	read = read == coded ? ysize + 2 * cw * ch : 0;
	for (int y = 0; y < h; y++) {
		for (int x = 0; x < w; x++) {
			ref[y * w + x] = pattern(x, y, 0);
		}
	}
	for (size_t y = 0; y < ch; y++) {
		for (size_t x = 0; x < cw; x++) {
			ref[ysize + y * cw + x] = pattern(2 * (int)x, 2 * (int)y, 1);
			ref[ysize + cw * ch + y * cw + x] = pattern(2 * (int)x, 2 * (int)y, 2);
		}
	}
	double py = psnr(dec, ref, ysize), pu = psnr(dec + ysize, ref + ysize, cw * ch), pv = psnr(dec + ysize + cw * ch, ref + ysize + cw * ch, cw * ch);

	printf("%-14s %4dx%-4d Y %5.2f U %5.2f V %5.2f dB  %6zu bytes\n", name, w, h, py, pu, pv, total);
	if (bar_y > 0) {
		CHECK(read == ysize + 2 * cw * ch && py >= bar_y && pu >= bar_c && pv >= bar_c, "%s: PSNR %.2f/%.2f/%.2f under %.1f/%.1f", name, py, pu, pv, bar_y, bar_c);
	}
	free(dec), free(ref);
}

static void
encode(const char *name, int w, int h, OSType format, double bar_y, double bar_c)
{
	VTCompressionSessionRef session = session_for(w, h, CFSTR("org.scion.videoencoder.hevc.kvazaar"));
	CFBooleanRef hardware = NULL;

	if (session == NULL) {
		return;
	}
	OSStatus status = set_like_cmphoto(session, 0.75, "kVTProfileLevel_HEVC_Main_AutoLevel");
	CHECK(status == noErr, "%s: CMPhoto's properties refused: %d", name, (int)status);
	status = VTSessionCopyProperty(session, kVTCompressionPropertyKey_UsingHardwareAcceleratedVideoEncoder, NULL, &hardware);
	CHECK(status == noErr && hardware == kCFBooleanFalse, "%s: the encoder does not say it is software (%d)", name, (int)status);
	if (hardware != NULL) {
		CFRelease(hardware);
	}
	CVPixelBufferRef image = picture(w, h, format);

	got_count = 0;
	got_status = -1;
	struct timespec t0, t1;

	clock_gettime(CLOCK_MONOTONIC, &t0);
	status = VTCompressionSessionEncodeFrame(session, image, CMTimeMake(0, 30), CMTimeMake(1, 30), NULL, NULL, NULL);
	CHECK(status == noErr, "%s: EncodeFrame %d", name, (int)status);
	status = VTCompressionSessionCompleteFrames(session, kCMTimeInvalid);
	clock_gettime(CLOCK_MONOTONIC, &t1);
	CHECK(status == noErr && got_count == 1 && got_status == noErr && got != NULL, "%s: complete %d, %d outputs, status %d", name, (int)status,
	    got_count, (int)got_status);
	printf("%-14s %.1f ms through VideoToolbox\n", name, (t1.tv_sec - t0.tv_sec) * 1e3 + (t1.tv_nsec - t0.tv_nsec) / 1e6);
	if (got != NULL) {
		decode_and_compare(name, got, w, h, bar_y, bar_c);
		CFRelease(got);
		got = NULL;
	}
	CVPixelBufferRelease(image);
	VTCompressionSessionInvalidate(session);
	CFRelease(session);
}

int
main(int argc, char **argv)
{
	if (argc != 4) {
		fprintf(stderr, "usage: hevcenc27test LIBRARY FFMPEG SCRATCHDIR\n");
		return 2;
	}
	ffmpeg = argv[2];
	scratch = argv[3];
	setenv("HEVCENC27_TEST", "1", 1);
	setenv("HEVCENC27_STDERR", "1", 1);
	void *library = dlopen(argv[1], RTLD_NOW);
	int (*reg)(void) = library != NULL ? (int (*)(void))dlsym(library, "hevcenc27_register") : NULL;

	CHECK(reg != NULL, "no library or no hevcenc27_register: %s", dlerror());
	if (reg == NULL) {
		return 1;
	}
	CHECK(reg() == 0, "the encoder did not register");

	/* the bars: about 3 dB under what the pinned kvazaar gives at quality 0.75 */
	encode("vt-icon", 120, 120, kCVPixelFormatType_420YpCbCr8BiPlanarFullRange, 44.0, 44.0);
	encode("vt-poster", 640, 1386, kCVPixelFormatType_420YpCbCr8BiPlanarFullRange, 44.0, 44.0);
	encode("vt-odd", 75, 51, kCVPixelFormatType_420YpCbCr8BiPlanarFullRange, 44.0, 44.0);
	/* a format the encoder does not take: VideoToolbox converts it to one it does (no bar: the conversion is VideoToolbox's) */
	encode("vt-bgra", 200, 120, kCVPixelFormatType_32BGRA, 0, 0);

	/* what it must refuse: a 10-bit profile */
	VTCompressionSessionRef session = session_for(64, 64, CFSTR("org.scion.videoencoder.hevc.kvazaar"));

	if (session != NULL) {
		OSStatus status = set_like_cmphoto(session, 0.75, "kVTProfileLevel_HEVC_Main10_AutoLevel");

		CHECK(status != noErr, "a Main 10 profile was taken");
		VTCompressionSessionInvalidate(session);
		CFRelease(session);
	}
	printf("hevcenc27test: %d checks, %d failed\n", checks, failures);
	return failures != 0;
}
