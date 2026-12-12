/*
 * SPDX-License-Identifier: MIT-0
 *
 * tools/ios27/hevcenc/heicprobe.c: the phone test's probe for HEIC writing (docs/ios27/HEVC-ENCODE.md). Run as a launchd
 * job (heicprobe.plist), not from the console's shell: a program started there cannot reach videocodecd or the other
 * daemons a HEIC write uses (docs/ios27/DEVSH.md). It prints, to stdout and the console, lines starting "HEICPROBE:":
 *   - the 'hvc1' encoders VideoToolbox knows in this process (the S9's software one is registered in videocodecd, so it
 *     shows here only when the library was inserted into this program too);
 *   - a compression session for 'hvc1' with no encoder named: which encoder VideoToolbox chose, hardware or not, one
 *     picture through it;
 *   - ImageIO writing HEIC files (as PosterBoard's snapshots and chronod's icons are written: CMPhoto under ImageIO) of a
 *     made-up picture at two sizes, read back, compared with what went in (PSNR of R, G, B against a bar);
 *   - a last line "HEICPROBE: RESULT PASS" or "HEICPROBE: RESULT FAIL (...)"; the exit status says the same.
 * It writes only under /private/var/tmp (the files are removed unless HEICPROBE_KEEP is set). No sound, no light.
 */
#include <CoreFoundation/CoreFoundation.h>
#include <CoreGraphics/CoreGraphics.h>
#include <CoreMedia/CoreMedia.h>
#include <CoreVideo/CoreVideo.h>
#include <ImageIO/ImageIO.h>
#include <VideoToolbox/VideoToolbox.h>
#include <fcntl.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define BAR_DB 30.0     /* RGB -> 4:2:0 -> HEVC at quality 0.75 -> RGB, a smooth picture: kvazaar gives about 40 on a Mac */

static int failures;
static char failed_what[200];

static void say(const char *format, ...) __attribute__((format(printf, 1, 2)));

static void
say(const char *format, ...)
{
	static int console = -2;
	char line[400];
	va_list ap;
	int n = snprintf(line, sizeof(line), "HEICPROBE: ");

	va_start(ap, format);
	n += vsnprintf(line + n, sizeof(line) - (size_t)n, format, ap);
	va_end(ap);
	if (n > (int)sizeof(line) - 2) {
		n = sizeof(line) - 2;
	}
	line[n++] = '\n';
	fwrite(line, 1, (size_t)n, stdout);
	fflush(stdout);
	if (console == -2) {
		console = open("/dev/console", O_WRONLY | O_NOCTTY | O_NONBLOCK);
	}
	if (console >= 0) {
		(void)write(console, line, (size_t)n);
	}
}

static void
fail(const char *what)
{
	if (failures++ == 0) {
		snprintf(failed_what, sizeof(failed_what), "%s", what);
	}
}

static double
now_ms(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}

static char *
string(CFStringRef s)
{
	static char buffer[4][200];
	static int at;
	char *b = buffer[at++ % 4];

	if (s == NULL || CFGetTypeID(s) != CFStringGetTypeID() || !CFStringGetCString(s, b, 200, kCFStringEncodingUTF8)) {
		snprintf(b, 200, "(none)");
	}
	return b;
}

static void
list_encoders(void)
{
	CFArrayRef list = NULL;
	int n = 0;

	if (VTCopyVideoEncoderList(NULL, &list) != noErr || list == NULL) {
		say("no encoder list from VideoToolbox");
		return;
	}
	for (CFIndex i = 0; i < CFArrayGetCount(list); i++) {
		CFDictionaryRef e = CFArrayGetValueAtIndex(list, i);
		CFNumberRef type = CFDictionaryGetValue(e, kVTVideoEncoderList_CodecType);
		int32_t codec = 0;

		if (type != NULL) {
			CFNumberGetValue(type, kCFNumberSInt32Type, &codec);
		}
		if (codec != kCMVideoCodecType_HEVC) {
			continue;
		}
		CFBooleanRef hardware = CFDictionaryGetValue(e, CFSTR("IsHardwareAccelerated"));

		say("in this process, an 'hvc1' encoder: %s (%s), %s", string(CFDictionaryGetValue(e, kVTVideoEncoderList_EncoderID)),
		    string(CFDictionaryGetValue(e, kVTVideoEncoderList_EncoderName)), hardware == kCFBooleanTrue ? "hardware" : "software");
		n++;
	}
	say("in this process, %d 'hvc1' encoder(s) (none is expected unless the library was inserted here: videocodecd has it)", n);
	CFRelease(list);
}

static int session_outputs;
static OSStatus session_status = -1;
static size_t session_bytes;

static void
output(void *ref, void *frame, OSStatus status, VTEncodeInfoFlags flags, CMSampleBufferRef sample)
{
	(void)ref, (void)frame, (void)flags;
	session_outputs++;
	session_status = status;
	session_bytes = sample != NULL ? CMSampleBufferGetTotalSampleSize(sample) : 0;
}

static void
probe_session(void)
{
	VTCompressionSessionRef session = NULL;
	CVPixelBufferRef image = NULL;
	CFStringRef id = NULL;
	CFBooleanRef hardware = NULL;
	double began = now_ms();
	OSStatus status = VTCompressionSessionCreate(NULL, 256, 256, kCMVideoCodecType_HEVC, NULL, NULL, NULL, output, NULL, &session);

	if (status != noErr) {
		say("an 'hvc1' compression session: none (%d)", (int)status);
		fail("no hvc1 compression session");
		return;
	}
	VTSessionCopyProperty(session, kVTCompressionPropertyKey_EncoderID, NULL, &id);
	VTSessionCopyProperty(session, kVTCompressionPropertyKey_UsingHardwareAcceleratedVideoEncoder, NULL, &hardware);
	say("an 'hvc1' compression session: encoder %s, %s", string(id), hardware == kCFBooleanTrue ? "hardware" :
	    hardware == kCFBooleanFalse ? "software" : "hardware or not: not said");
	if (CVPixelBufferCreate(NULL, 256, 256, kCVPixelFormatType_420YpCbCr8BiPlanarFullRange, NULL, &image) == kCVReturnSuccess) {
		CVPixelBufferLockBaseAddress(image, 0);
		for (size_t p = 0; p < 2; p++) {
			uint8_t *base = CVPixelBufferGetBaseAddressOfPlane(image, p);
			size_t stride = CVPixelBufferGetBytesPerRowOfPlane(image, p), rows = CVPixelBufferGetHeightOfPlane(image, p);

			for (size_t y = 0; y < rows; y++) {
				for (size_t x = 0; x < stride; x++) {
					base[y * stride + x] = (uint8_t)(p == 0 ? x + y : 128 + (int)(40 * sin(x / 7.0)));
				}
			}
		}
		CVPixelBufferUnlockBaseAddress(image, 0);
		status = VTCompressionSessionEncodeFrame(session, image, CMTimeMake(0, 1), kCMTimeInvalid, NULL, NULL, NULL);
		if (status == noErr) {
			status = VTCompressionSessionCompleteFrames(session, kCMTimeInvalid);
		}
		CVPixelBufferRelease(image);
	}
	say("  one 256x256 picture: %s, status %d, %zu bytes, %.1f ms with the session's start", status == noErr && session_outputs == 1 &&
	    session_status == noErr && session_bytes > 0 ? "encoded" : "NOT encoded", (int)(status != noErr ? status : session_status),
	    session_bytes, now_ms() - began);
	if (!(status == noErr && session_outputs == 1 && session_status == noErr && session_bytes > 0)) {
		fail("the hvc1 session gave no picture");
	}
	if (id != NULL) {
		CFRelease(id);
	}
	if (hardware != NULL) {
		CFRelease(hardware);
	}
	VTCompressionSessionInvalidate(session);
	CFRelease(session);
}

static uint8_t
channel(int x, int y, int c, int w, int h)
{
	double u = (double)x / w, v = (double)y / h;
	double value = c == 0 ? 128 + 100 * sin(6.0 * u + 2.0 * v) : c == 1 ? 40 + 180 * v : 128 + 90 * cos(9.0 * u * v + 1.0);

	return (uint8_t)(value < 0 ? 0 : value > 255 ? 255 : value);
}

static void
probe_heic(int w, int h)
{
	char path[200];
	size_t stride = (size_t)w * 4;
	uint8_t *rgba = malloc(stride * h), *back = calloc(stride, (size_t)h);
	CGColorSpaceRef srgb = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);

	snprintf(path, sizeof(path), "/private/var/tmp/heicprobe-%dx%d.heic", w, h);
	for (int y = 0; y < h; y++) {
		for (int x = 0; x < w; x++) {
			uint8_t *p = rgba + y * stride + x * 4;

			p[0] = channel(x, y, 0, w, h), p[1] = channel(x, y, 1, w, h), p[2] = channel(x, y, 2, w, h), p[3] = 255;
		}
	}
	CGContextRef in = CGBitmapContextCreate(rgba, (size_t)w, (size_t)h, 8, stride, srgb, kCGImageAlphaNoneSkipLast);
	CGImageRef image = in != NULL ? CGBitmapContextCreateImage(in) : NULL;
	CFURLRef url = CFURLCreateFromFileSystemRepresentation(NULL, (const UInt8 *)path, (CFIndex)strlen(path), false);
	CGImageDestinationRef out = url != NULL ? CGImageDestinationCreateWithURL(url, CFSTR("public.heic"), 1, NULL) : NULL;
	double began = now_ms();
	bool written = false;

	if (out == NULL) {
		say("HEIC %dx%d: ImageIO gives no HEIC writer", w, h);
		fail("no HEIC writer");
	} else if (image != NULL) {
		double quality = 0.75;
		CFNumberRef q = CFNumberCreate(NULL, kCFNumberDoubleType, &quality);
		const void *keys[] = { kCGImageDestinationLossyCompressionQuality };
		const void *values[] = { q };
		CFDictionaryRef options = CFDictionaryCreate(NULL, keys, values, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);

		CGImageDestinationAddImage(out, image, options);
		written = CGImageDestinationFinalize(out);
		CFRelease(options);
		CFRelease(q);
		CFRelease(out);
	}
	double ms = now_ms() - began;
	struct stat st;

	if (out != NULL) {
		if (!written || stat(path, &st) != 0 || st.st_size == 0) {
			say("HEIC %dx%d: NOT written (%.0f ms; CMPhoto's error is in the log: -12782 is \"no encoder\")", w, h, ms);
			fail("HEIC not written");
		} else {
			say("HEIC %dx%d: written, %lld bytes in %.0f ms", w, h, (long long)st.st_size, ms);
		}
	}
	if (written) {
		CGImageSourceRef source = CGImageSourceCreateWithURL(url, NULL);
		CGImageRef read = source != NULL ? CGImageSourceCreateImageAtIndex(source, 0, NULL) : NULL;
		CFStringRef type = source != NULL ? CGImageSourceGetType(source) : NULL;

		if (read == NULL || CGImageGetWidth(read) != (size_t)w || CGImageGetHeight(read) != (size_t)h) {
			say("HEIC %dx%d: read back: %s", w, h, read == NULL ? "no picture" : "the wrong size");
			fail("HEIC not read back");
		} else {
			CGContextRef ctx = CGBitmapContextCreate(back, (size_t)w, (size_t)h, 8, stride, srgb, kCGImageAlphaNoneSkipLast);
			double err[3] = { 0, 0, 0 }, db[3];

			CGContextDrawImage(ctx, CGRectMake(0, 0, w, h), read);
			CGContextRelease(ctx);
			for (size_t i = 0; i < (size_t)w * h; i++) {
				for (int c = 0; c < 3; c++) {
					double d = (double)rgba[i * 4 + c] - back[i * 4 + c];

					err[c] += d * d;
				}
			}
			for (int c = 0; c < 3; c++) {
				db[c] = err[c] == 0 ? 99 : 10 * log10(255.0 * 255.0 / (err[c] / ((double)w * h)));
			}
			bool ok = db[0] >= BAR_DB && db[1] >= BAR_DB && db[2] >= BAR_DB;

			say("HEIC %dx%d: read back as %s, PSNR R %.1f G %.1f B %.1f dB (bar %.0f): %s", w, h, string(type), db[0], db[1], db[2],
			    BAR_DB, ok ? "pass" : "FAIL");
			if (!ok) {
				fail("HEIC read back unlike what was written");
			}
		}
		if (read != NULL) {
			CGImageRelease(read);
		}
		if (source != NULL) {
			CFRelease(source);
		}
	}
	if (getenv("HEICPROBE_KEEP") == NULL) {
		unlink(path);
	}
	if (url != NULL) {
		CFRelease(url);
	}
	if (image != NULL) {
		CGImageRelease(image);
	}
	if (in != NULL) {
		CGContextRelease(in);
	}
	CGColorSpaceRelease(srgb);
	free(rgba);
	free(back);
}

int
main(void)
{
	say("start (pid %d, uid %d)", getpid(), getuid());
	list_encoders();
	probe_session();
	probe_heic(512, 512);
	probe_heic(1440, 2960);         /* the S9's screen: a wallpaper snapshot's size */
	if (failures == 0) {
		say("RESULT PASS");
	} else {
		say("RESULT FAIL (%d; first: %s)", failures, failed_what);
	}
	return failures != 0;
}
