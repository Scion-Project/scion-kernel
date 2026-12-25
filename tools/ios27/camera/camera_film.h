// SPDX-License-Identifier: MIT-0
/*
 * tools/ios27/camera/camera_film.h: what a film is made as on the S9, and which of its pictures are left out when the encoder
 * does not keep up (camera_film.c uses it). Plain C, tested on the host (h264_avcc_test.c). The rules are danstronics'
 * (https://github.com/danstronics/ios27-s9plus-exynos, 25 December 2026, in its camera27.c).
 */
#ifndef SCION_CAMERA_FILM_H
#define SCION_CAMERA_FILM_H

#include <stdbool.h>

#define CAMERA_FILM_LONG        1280
#define CAMERA_FILM_SHORT       720
#define CAMERA_FILM_RATE        10000000
#define CAMERA_FILM_LATE        0.25            /* seconds */
#define CAMERA_FILM_JUMP        5.0             /* seconds: another clock, or another film */

/* a film of this size is made as 1280x720 (upright: 720x1280); a smaller one (a thumbnail's, a preview's) stays as it is */
static inline bool
camera_film_size(int width, int height, int *to_width, int *to_height)
{
	if (width <= 0 || height <= 0 || (long long)width * height < (long long)CAMERA_FILM_LONG * CAMERA_FILM_SHORT) {
		return false;
	}
	*to_width = width >= height ? CAMERA_FILM_LONG : CAMERA_FILM_SHORT;
	*to_height = width >= height ? CAMERA_FILM_SHORT : CAMERA_FILM_LONG;
	return true;
}

/* zeroed: before the first picture */
struct camera_film_clock {
	bool started;
	double least, before;           /* the pictures' clock may stand off from the host's by a constant: the least offset seen */
};

/*
 * A picture comes to the encoder `offset` seconds (the host's clock now, less the picture's own time) after it was taken.
 * true: leave it out. One that carries a mark of the recording's (its start, its stop) never is, and none while the
 * encoder is the chip's.
 */
static inline bool
camera_film_leave_out(struct camera_film_clock *c, double offset, bool marked, bool block_encodes)
{
	if (!c->started || offset < c->least || offset - c->before > CAMERA_FILM_JUMP || c->before - offset > CAMERA_FILM_JUMP) {
		c->least = offset;
		c->started = true;
	}
	c->before = offset;
	return !marked && !block_encodes && offset - c->least > CAMERA_FILM_LATE;
}

#endif
