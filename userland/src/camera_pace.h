/*
 * The frame worker's arithmetic (userland/src/camera_device.c), apart from the worker so that it can be run on any
 * machine (tools/camera-pace-test.sh): the processor's ticks as microseconds, cam_pace's steps, cam_idle_stop's count;
 * what the worker makes of a frame's header and of a failed read(), the ISP's zoom for a frame, which outputs a frame
 * goes to. Plain C: nothing of CoreMedia's here.
 */
#ifndef CAMERA_PACE_H
#define CAMERA_PACE_H

#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

/*
 * mach_absolute_time()'s ticks as microseconds, by mach_timebase_info()'s numer/denom: ticks * numer / denom / 1000,
 * rounded down, worked out so that ticks * numer is never formed whole. The Galaxy S9's counter is 26 MHz (500/13): the
 * plain product is good for 44 years there, but a timebase given unreduced (1000000000/26000000) would pass 64 bits
 * after 11.8 minutes and the worker's clock would jump back: cam_idle_stop would then never count its time.
 * (q * numer + r * numer / denom is exactly floor(ticks * numer / denom) for ticks = q * denom + r.)
 */
static inline uint64_t
camera_ticks_to_us(uint64_t ticks, uint32_t numer, uint32_t denom)
{
	if (denom == 0) {
		return 0;
	}
	return (ticks / denom * numer + ticks % denom * numer / denom) / 1000u;
}

/*
 * cam_pace: the step (a picture each 1, 2 or 3 frames) for the hottest zone MC, millidegrees, from the step EVERY: up at
 * 72 and 80 C, down 4 C under each (76 and 68 C). MC of -273000 or less: not known, the step as it was.
 */
static inline int
camera_pace_every(int every, int32_t mc)
{
	if (mc <= -273000) {
		return every;   /* (not known: as it was) */
	}
	if (mc >= 80000) {
		return 3;
	}
	if (mc >= 72000) {
		return every == 3 && mc >= 76000 ? 3 : 2;
	}
	return every >= 2 && mc >= 68000 ? 2 : 1;
}

/* cam_pace: whether frame FRAME (counted from 1) gives its moving pictures at the step EVERY */
static inline bool
camera_pace_picture(int every, uint64_t frame)
{
	return every <= 1 || frame % (uint64_t)every == 0;
}

/*
 * cam_idle_stop, once a frame: true when the worker is to stop -- the graph has not run the stream for IDLE_STOP_MS
 * (0: never). *IDLE_SINCE is the worker's: when the graph was last seen not running, 0 while it runs.
 */
static inline bool
camera_idle_step(uint64_t *idle_since, bool graph_running, uint64_t now_ms, long idle_stop_ms)
{
	if (idle_stop_ms <= 0) {
		return false;
	}
	if (graph_running) {
		*idle_since = 0;
		return false;
	}
	if (*idle_since == 0) {
		*idle_since = now_ms != 0 ? now_ms : 1;
		return false;
	}
	return now_ms - *idle_since >= (uint64_t)idle_stop_ms;
}


/*
 * A frame's header, read alone, that no buffer is to be sized from: shorter than the worker's struct (HEAD_SIZE) or
 * longer than a page, no picture, lines shorter than the picture, or a frame over 64 MB.
 */
static inline bool
camera_header_bad(uint32_t header_bytes, size_t head_size, uint32_t width, uint32_t height, uint32_t stride)
{
	return header_bytes < head_size || header_bytes > 4096 || height == 0 || width == 0 || stride < width ||
	    (uint64_t)stride * height > (64u << 20);
}

/* a read() of the device that did not give what was asked (N, ERR its errno): 1 toward the worker's five, 0 for EAGAIN */
static inline int
camera_read_failure(ssize_t n, int err)
{
	return n < 0 && err == EAGAIN ? 0 : 1;
}

/*
 * How much closer than the wide camera's the telephoto's picture is, from the kernel's kern.hakios.camera_tele_zoom in
 * hundredths (KNOWN: it was there): 2 where the kernel does not say, the Galaxy S9+'s 26 and 52 mm.
 */
static inline float
camera_tele_lens(bool known, int hundredths)
{
	return known && hundredths >= 110 && hundredths <= 2000 ? (float)hundredths / 100 : 2.0f;
}

/* whether the back camera at ZOOM takes the telephoto's frames, ON_TELE: it does now. Back at 0.95 of the lens's, no flapping */
static inline bool
camera_on_tele(float zoom, bool on_tele, float lens)
{
	return zoom >= (on_tele ? lens * 0.95f : lens);
}

/*
 * The ISP's zoom for a frame (*ZOOM, *LENS_ZOOM) from the stream's ZOOM: the telephoto's frames (ON_TELE) are already
 * TELE_LENS times the wide camera's, never under 1; a stand-in's (STAND_IN) are zoomed FALLBACK more, to MAX_ZOOM at most.
 */
static inline void
camera_frame_zoom(float zoom, bool on_tele, bool stand_in, float fallback, float tele_lens, float max_zoom, float *isp_zoom,
    float *lens_zoom)
{
	*isp_zoom = zoom;
	*lens_zoom = 0;
	if (on_tele) {
		*lens_zoom = tele_lens;
		*isp_zoom = zoom / tele_lens < 1 ? 1 : zoom / tele_lens;
	} else if (stand_in) {
		*isp_zoom = zoom * fallback > max_zoom ? max_zoom : zoom * fallback;
	}
}

/*
 * Whether output I (READY: it has a handler and a config; ENABLED) gets this frame: the first output always, the others
 * when enabled; the photograph (STILL) only when one is asked for (STILLS_WANTED), the moving pictures only when cam_pace
 * gives this frame's (PICTURE).
 */
static inline bool
camera_output_gets(bool ready, bool enabled, int i, bool still, unsigned stills_wanted, bool picture)
{
	if (!ready || !(enabled || i == 0)) {
		return false;
	}
	if (still && stills_wanted == 0) {
		return false;
	}
	return still || picture;
}

#endif
