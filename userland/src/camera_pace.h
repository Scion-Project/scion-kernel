/*
 * The frame worker's arithmetic (userland/src/camera_device.c), apart from the worker so that it can be run on any
 * machine (tools/camera-pace-test.sh): the processor's ticks as microseconds, cam_pace's steps, cam_idle_stop's count.
 * Plain C: nothing of CoreMedia's here.
 */
#ifndef CAMERA_PACE_H
#define CAMERA_PACE_H

#include <stdbool.h>
#include <stdint.h>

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

#endif
