/*
 * SPDX-License-Identifier: MIT-0
 *
 * Which failures of a capture session's audio source the camera runs without (camera27.c's audio_source_start).
 *
 * Camera.app's session has an audio input (BWAudioSourceNode), for video. The graph starts its source nodes late and
 * takes the first error any of them gives as the whole graph's: the session sends AVCaptureSessionRuntimeError to the
 * application, which takes the session down and builds it again. The preview then comes in bursts of a few frames,
 * with the sensor powering down between bursts, for as long as the app is open. That error is the node's, not the
 * camera's, so for these two the node is told it started. It then produces no sound and the picture runs:
 *   'nope'   the HAL's "no such thing": no capture audio at all (the S9 until its audio plug-in had inputs);
 *   -10868   kAudioUnitErr_FormatNotSupported: there is an input (HakiosAudio.driver's, 16-bit integer PCM at one
 *            rate), but the capture audio unit cannot be given the format it asks for. Seen on 18 December 2026,
 *            phone 2, both cameras: 25 runtime errors in 40 s, each "An unknown error occurred (-10868)".
 * Any other failure still takes the session down.
 *
 * Plain C, so the decision is tested on the host (tools/ios27/camera/camera_audio_test.c).
 */
#ifndef CAMERA_AUDIO_H
#define CAMERA_AUDIO_H

#include <stdbool.h>

#define CAMERA_AUDIO_NO_SUCH_THING      1852797029L     /* 'nope' */
#define CAMERA_AUDIO_FORMAT_NOT_SUPPORTED (-10868L)     /* kAudioUnitErr_FormatNotSupported */

/* the audio source's start came back with started and, when it failed, an error with this code (has_error false: none) */
static inline bool
camera_audio_start_taken_as_started(bool started, bool has_error, long code)
{
	if (started || !has_error) {
		return false;   /* started, or failed with no error to clear: as it came */
	}
	return code == CAMERA_AUDIO_NO_SUCH_THING || code == CAMERA_AUDIO_FORMAT_NOT_SUPPORTED;
}

#endif
