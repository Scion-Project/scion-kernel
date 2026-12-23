/*
 * SPDX-License-Identifier: MIT-0
 *
 * The formats the cameras' streams offer on iOS 27 (cam.dylib, HAKIOS_CAMERA_N104), in place of camera_device.c's two.
 *
 * Why: on iOS 27 the capture stack makes the cameras' AVCaptureDevice formats, and from them the session presets, out of
 * CMCapture's N104/AVCaptureSession.plist (the iPhone 11's). Each AVCaptureDeviceFormat there names a stream format of
 * the plist's FigCaptureStreamFormats ("12MP" names "Photo", "1080p30" names "Video-FullSensor-FES-30", ...), and the
 * named format is looked for in the stream's SupportedFormatsArray. An AVCaptureDeviceFormat whose stream format is not
 * found is dropped; a preset whose format is dropped is not supported. iOS 27.0.1's CMCapture (24A446's shared cache,
 * csu_resolveFormatIndexForNamedStreamFormat, read 17 November 2026: its logic only) takes the first entry of
 * SupportedFormatsArray, Experimental ones left out, for which all of these hold:
 *   SensorWidth and SensorHeight are the plist's;
 *   VideoIsBinned is the plist's Binned; SensorHDRMode > 0 is its HDR;
 *   FrontEndScalerOutputWidth and ...Height are both > 0 exactly when the plist says FES, and then are its FESWidth and
 *   FESHeight;
 *   SIFREnabled is the plist's (and, both on, SIFRBinningFactor the same, 0 counting as 1);
 *   VideoMaxFrameRate is the plist's MaxFrameRate where it names one;
 *   QuadraBinningFactor, OptimizedForMidFrameSynchronization and SensorSigningEnabled as the plist's (none of them here).
 * The companion formats a named format lists (NonSIFRCompanionFormat, FESCompanionFormats, DepthCompanionFormat) are
 * looked for the same way; one not found is only left out.
 *
 * camera_device.c's formats had no SIFREnabled, while N104's "Photo", "Video-60" (back) and "Video-30" (front) say
 * SIFREnabled: so none of them was found, the cameras had no formats, and Camera.app said "unsupported session preset
 * AVCaptureSessionPresetPhoto" and could not add the camera to its session (phone 1, 17 November 2026, front and back).
 *
 * The entries below are N104's stream formats of the app's Photo mode and of 4K video, front and back. The formats behind
 * a front-end scaler (FES: "Video-FullSensor-FES-30", which 1080p30, 720p30 and 1920 x 1440 name) are not offered: with
 * one, Camera.app's Photo mode took 1920 x 1440 and cameracaptured threw an exception sizing an output buffer
 * (-[BWMultiStreamCameraSourceNode _bytesPerOutputBufferForOutputConfiguration:outputID:], FigCapturePixelFormat-
 * BytesPerPixel: a pixel format it does not know; phone 1, 17 November 22:49). So 1080p video has no format yet. The sizes and rates are the plist's: the S9's sensors give 1632 x 1224 (front) and
 * 2016 x 1512 (rear) at 30 frames a second, and every picture is scaled from that to what an output asks for, as before
 * (camera_device.c, camera_isp.c). A rate above 30 is only what a format may be asked for: the frames still come at 30.
 * SIFR ("secondary image frame readout") is the iPhone's sensor interleaving a second, shorter exposure; the S9 has none
 * and no such frames are made. The front camera also offers "Photo"'s NonSIFRCompanionFormat (the same size without
 * SIFR), which the stack takes when it does not want SIFR. Formats at 120 and 240 frames a second, binned ones and the
 * back camera's non-SIFR companion (4224 x 3176 at 120) are not offered. NOT RUN ON A PHONE.
 */
#include <CoreFoundation/CoreFoundation.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <unistd.h>
#include "camera_formats.h"

void hakios_camera_say(const char *format, ...) __attribute__((format(printf, 1, 2)));    /* camera_say.c */
extern int hakios_camera_trace;                                                         /* camera_say.c */

/*
 * THE iPhone 14 Pro (D73), the Pixel 10's identity: iOS 27.3's CMCapture (24C69) for that phone has D73/AVCaptureSession.plist
 * instead, and other sizes in it. The same rule, the same choice of formats; its video formats bin the second exposure by
 * two. Its ultra-wide and telephoto cameras take the back camera's formats, and the ultra-wide has one more, of its whole
 * field of view. Read from the plist on the build machine, 23 December 2026: names and numbers only. Which phone's plist
 * the system has says which rows are offered.
 */
struct stream_format {
	uint32_t        sensors;                /* bit n: the kernel's sensor n. 1 back, 2 front, 3 ultra-wide, 4 telephoto */
	const char      *name;                  /* the plist's FigCaptureStreamFormats name, for the trace */
	int             width, height, fps;     /* SensorWidth, SensorHeight, VideoMaxFrameRate */
	bool            sifr;                   /* SIFREnabled */
	int             sifr_binning;           /* SIFRBinningFactor (0: not said, 1) */
};

#define BACK    (1u << 1)
#define FRONT   (1u << 2)
#define WIDEST  (1u << 3)
#define TELE    (1u << 4)

static const struct stream_format n104[] = {
	{ BACK, "Photo", 4224, 3168, 60, true, 0 },                     /* 12MP, 8MP, 5MP: AVCaptureSessionPresetPhoto */
	{ BACK, "Video-60", 4224, 2384, 60, true, 0 },                  /* UHD30, UHD60 */
	{ FRONT, "Photo", 4032, 3024, 30, true, 0 },                    /* 12MP: AVCaptureSessionPresetPhoto */
	{ FRONT, "Video-30", 4032, 2272, 30, true, 0 },                 /* UHD30 */
	{ FRONT, "Photo's NonSIFRCompanionFormat", 4032, 3024, 30, false, 0 },
};
static const struct stream_format d73[] = {
	{ BACK | WIDEST | TELE, "Photo", 4224, 3024, 60, true, 0 },     /* 12MP, 8MP, 5MP */
	{ BACK | WIDEST | TELE, "Video-30", 4224, 2640, 30, true, 2 },  /* UHD30 */
	{ BACK | WIDEST | TELE, "Video-60", 4224, 2640, 60, true, 2 },  /* UHD60 */
	{ WIDEST, "Video-FullFOV-60", 4224, 3024, 60, true, 2 },
	{ FRONT, "Photo", 4032, 3024, 30, true, 0 },                    /* 12MP */
	{ FRONT, "Video-30", 4032, 2528, 30, true, 0 },                 /* UHD30 */
	{ FRONT, "Photo's NonSIFRCompanionFormat", 4032, 3024, 30, false, 0 },
};

#define PLISTS  "/System/Library/PrivateFrameworks/CMCapture.framework/"

/* the rows of the phone this system is for; N104's when neither is found, as before there was a second */
static const struct stream_format *
rows(size_t *n, const char **phone)
{
	if (access(PLISTS "D73/AVCaptureSession.plist", F_OK) == 0) {
		*n = sizeof(d73) / sizeof(d73[0]);
		*phone = "D73";
		return d73;
	}
	*n = sizeof(n104) / sizeof(n104[0]);
	*phone = "N104";
	return n104;
}

static void
put_number(CFMutableDictionaryRef d, const char *key, int value)
{
	CFStringRef k = CFStringCreateWithCString(NULL, key, kCFStringEncodingUTF8);
	CFNumberRef n = CFNumberCreate(NULL, kCFNumberIntType, &value);

	CFDictionarySetValue(d, k, n);
	CFRelease(n);
	CFRelease(k);
}

/*
 * The IntermediateTap output, listed so that iOS 27's graph can weigh it: BWMultiStreamCameraSourceNode compares the
 * bandwidth of PrimaryScaler with IntermediateTap (for video) and of IntermediateTap with SecondaryScaler (for the
 * preview) from each output's SupportedPixelFormats (_bytesPerOutputBufferForOutputConfiguration:outputID:). With no
 * IntermediateTap there the list is empty, its pixel format 0, and cameracaptured aborts: "Unknown pixel format ()"
 * (phone 1, 17 November 23:05, at the shutter-less first configuration). It is offered in BGRA only, at the sensor's
 * size: four bytes a pixel against the scalers' one and a half, so the graph keeps the scalers, which camera_device.c
 * feeds; no frame is made for it.
 */
static void
add_intermediate_tap(CFMutableDictionaryRef format, int width, int height)
{
	CFDictionaryRef outputs = CFDictionaryGetValue(format, CFSTR("SupportedOutputs"));
	CFMutableDictionaryRef all = outputs != NULL ? CFDictionaryCreateMutableCopy(NULL, 0, outputs) :
	    CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
	CFMutableDictionaryRef tap = CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks,
	    &kCFTypeDictionaryValueCallBacks);
	int bgra = 0x42475241;  /* 'BGRA' */
	CFNumberRef pf = CFNumberCreate(NULL, kCFNumberIntType, &bgra);
	CFArrayRef pfs = CFArrayCreate(NULL, (const void **)&pf, 1, &kCFTypeArrayCallBacks);

	CFDictionarySetValue(tap, CFSTR("SupportedPixelFormats"), pfs);
	put_number(tap, "NativeWidth", width);
	put_number(tap, "NativeHeight", height);
	CFDictionarySetValue(all, CFSTR("IntermediateTap"), tap);
	CFDictionarySetValue(format, CFSTR("SupportedOutputs"), all);
	CFRelease(pfs);
	CFRelease(pf);
	CFRelease(tap);
	CFRelease(all);
}

/*
 * The StillImage output also offers 'xf20' (10-bit full range, biplanar 4:2:0): N104's photo formats say
 * UsesPacked10BitFirmwareStillImageOutputPixelFormat, and with it the source node keeps only 10-bit full-range formats for
 * the still image output (camera_tenbit.c, which draws it). camera_refuse.c answers that key NO, so a session normally
 * takes 420f; this is what one that still asks for 10 bits finds.
 */
static void
add_still_tenbit(CFMutableDictionaryRef format)
{
	CFDictionaryRef outputs = CFDictionaryGetValue(format, CFSTR("SupportedOutputs"));
	CFDictionaryRef still = outputs != NULL ? CFDictionaryGetValue(outputs, CFSTR("StillImage")) : NULL;
	CFArrayRef pfs = still != NULL ? CFDictionaryGetValue(still, CFSTR("SupportedPixelFormats")) : NULL;
	int xf20 = 0x78663230;  /* 'xf20' */

	if (pfs == NULL) {
		return;
	}
	CFMutableDictionaryRef all = CFDictionaryCreateMutableCopy(NULL, 0, outputs), one = CFDictionaryCreateMutableCopy(NULL, 0, still);
	CFMutableArrayRef more = CFArrayCreateMutableCopy(NULL, 0, pfs);
	CFNumberRef n = CFNumberCreate(NULL, kCFNumberIntType, &xf20);

	CFArrayAppendValue(more, n);
	CFDictionarySetValue(one, CFSTR("SupportedPixelFormats"), more);
	CFDictionarySetValue(all, CFSTR("StillImage"), one);
	CFDictionarySetValue(format, CFSTR("SupportedOutputs"), all);
	CFRelease(n);
	CFRelease(more);
	CFRelease(one);
	CFRelease(all);
}

CFArrayRef
scioncam_formats(uint32_t sensor, const char *camera, double fov, scioncam_format_fn make)
{
	CFMutableArrayRef formats = CFArrayCreateMutable(NULL, 0, &kCFTypeArrayCallBacks);
	const char *phone;
	size_t n;
	const struct stream_format *row = rows(&n, &phone);

	for (const struct stream_format *e = row; e < row + n; e++) {
		if (sensor > 31 || (e->sensors & 1u << sensor) == 0) {
			continue;
		}
		CFDictionaryRef base = make(e->width, e->height, e->fps, false, fov);
		CFMutableDictionaryRef f = CFDictionaryCreateMutableCopy(NULL, 0, base);

		CFRelease(base);
		CFDictionarySetValue(f, CFSTR("SIFREnabled"), e->sifr ? kCFBooleanTrue : kCFBooleanFalse);
		if (e->sifr_binning > 0) {
			put_number(f, "SIFRBinningFactor", e->sifr_binning);
		}
		add_intermediate_tap(f, e->width, e->height);
		add_still_tenbit(f);
		if (hakios_camera_trace) {
			hakios_camera_say("trace: stream (%s): format %ld is %s's \"%s\": %d x %d, at most %d a second%s", camera,
			    (long)CFArrayGetCount(formats), phone, e->name, e->width, e->height, e->fps, e->sifr ? ", SIFR" : "");
		}
		CFArrayAppendValue(formats, f);
		CFRelease(f);
	}
	if (CFArrayGetCount(formats) == 0) {
		CFRelease(formats);
		return NULL;
	}
	return formats;
}
