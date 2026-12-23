/* SPDX-License-Identifier: MIT-0 */
/*
 * The cameras userland/src/camera_device.c gives iOS, a stream each, and what the kernel says of its own
 * (kern.hakios.camera_*, drivers/camera). Included by camera_device.c alone.
 */
#ifndef CAMERA_TABLE_H
#define CAMERA_TABLE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/sysctl.h>
#include "camera_pace.h"
#include "hakios.camera.h"

/*
 * The device's cameras, a stream each, as the iPhone X's are in CMCapture's D22/AVCaptureSession.plist
 * (its devices' uniqueIDs, and the stream formats its formats and presets are matched to by sensor size
 * and frame rate): the wide camera as the back camera, the front one as the front camera. The kernel
 * gives one sensor's frames at a time; a stream's frames start with its own sensor's (camera_device.c's worker()).
 */
static const struct camera {
	uint32_t        sensor;         /* the kernel's (the frames' sensor, HAKIOS_CAMERA_SENSOR) */
	const char      *name, *unique_id;
	bool            turned;         /* its sensor the other way up from the iPhone's: the pictures turned half round */
	double          focal_length, f_number, pixel_size, fov;
	int             formats[2][3];  /* sensor width, height, frames a second of "Photo" and of a video format */
	uint32_t        fallback;       /* the sensor whose frames stand in when the kernel's is gone (0: none), zoomed as the telephoto's lens is */
	/*
	 * The zoom the camera's own picture is at, in the units the graph asks in (ZoomFactor). With the identity an
	 * iPhone 11, Camera.app sees a dual wide camera: 1.0 is the ultra-wide's picture, and its "1x" asks the wide
	 * camera for 2.0 -- which was taken as a digital zoom of 2 on the wide sensor: every picture, the photograph too,
	 * the middle quarter of the sensor, and the preview made the slow way, bilinearly between cells, at 9 a second
	 * (28.11). 0: 1. (Scion: none of the Galaxy S9's cameras below sets it, so their zoom is as it was: the S9's
	 * wide and telephoto lenses are lens_zoom's.)
	 */
	double          base_zoom;
} cameras[4] = {
#ifdef HAKIOS_CAMERA_N104
	/* iOS 27 (N104's plist): the streams offer tools/ios27/camera/camera_formats.c's formats; the lenses are the iPhone X's */
	{ 1, "Back Camera", "com.apple.avfoundation.avcapturedevice.built-in_video:0", false, 4.0, 1.8, 1.22, 65.0,
	  { { 4224, 3168, 60 }, { 4224, 2384, 60 } }, 0, 0 },  /* "Photo", "Video-60" */
	{ 2, "Front Camera", "com.apple.avfoundation.avcapturedevice.built-in_video:1", false, 2.87, 2.2, 1.0, 70.0,
	  { { 4032, 3024, 30 }, { 4032, 2272, 30 } }, 0, 0 },  /* "Photo", "Video-30" */
#else
	{ 1, "Back Camera", "com.apple.avfoundation.avcapturedevice.built-in_video:0", false, 4.0, 1.8, 1.22, 65.0,
	  { { 4032, 3024, 30 }, { 4224, 2376, 60 } }, 0, 0 },  /* "Photo", "Video-60" */
	{ 2, "Front Camera", "com.apple.avfoundation.avcapturedevice.built-in_video:1", false, 2.87, 2.2, 1.0, 70.0,
	  { { 3088, 2320, 30 }, { 3840, 2160, 30 } }, 0, 0 },  /* "Photo", "Video-30" */
#endif
	/*
	 * Star2's telephoto (the kernel's sensor 4, S5K3M3 on CSIS2) as D22's "Back Telephoto Camera" (built-in_video:2,
	 * whose baseCaptureDeviceUniqueID is the back camera's: its formats are named from the back camera's
	 * FigCaptureStreamFormats, so they are the back camera's here too). The iPhone X's telephoto: 6 mm, f/2.4, 1.0 um.
	 * If the kernel's telephoto fails (kern.hakios.camera_tele = 0), the wide camera's frames, zoomed as much.
	 */
	{ HAKIOS_CAMERA_SENSOR_TELE, "Back Telephoto Camera", "com.apple.avfoundation.avcapturedevice.built-in_video:2", false,
	  6.0, 2.4, 1.0, 35.0, { { 4032, 3024, 30 }, { 4224, 2376, 60 } }, 1, 0 },
	/*
	 * The ultra-wide (the kernel's sensor 3), where the kernel says it is there (kern.hakios.camera_ultrawide): the Pixel 10's.
	 * No lens to focus. The iPhone 14 Pro's: 2.22 mm, f/2.2, 1.0 um
	 */
	{ HAKIOS_CAMERA_SENSOR_ULTRAWIDE, "Back Ultra Wide Camera", "com.apple.avfoundation.avcapturedevice.built-in_video:5", false,
	  2.22, 2.2, 1.0, 106.0, { { 4032, 3024, 30 }, { 4224, 2376, 60 } }, 0, 0 },
};
#define CAMERAS (sizeof(cameras) / sizeof(cameras[0]))

/* a number the kernel's camera says; ELSE_ where it says none */
static inline uint32_t
kernel_says(const char *name, uint32_t else_)
{
	uint32_t v = 0;
	size_t n = sizeof(v);

	return sysctlbyname(name, &v, &n, NULL, 0) == 0 && n == sizeof(v) ? v : else_;
}

/* 0 no telephoto (or it failed), 1 offered, 2 offered and answered */
static inline uint32_t
tele_state(void)
{
	return kernel_says("kern.hakios.camera_tele", 0);
}

/* how much closer its lens is than the wide camera's */
static inline float
tele_lens(void)
{
	static float lens;              /* one for the boot: asked once, as every frame needs it */

	if (lens == 0) {
		uint32_t v = kernel_says("kern.hakios.camera_tele_zoom", 0);

		lens = camera_tele_lens(v != 0, (int)v);
	}
	return lens;
}

#endif /* CAMERA_TABLE_H */
