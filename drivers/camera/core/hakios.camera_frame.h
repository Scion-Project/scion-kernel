/* SPDX-License-Identifier: MIT-0 */
/*
 * What a frame of /dev/hakios-camera is made of, whichever phone's hardware took it, in plain C with no kernel headers, so
 * that tools/camera_core_test.c checks it on a computer (tools/camera-core-test.sh):
 *
 *   cam_raw10_line()  a line of the hardware's pixels, 16 bits each with the value in the low ten, as MIPI RAW10: four
 *                     pixels in five bytes, the four high bytes first and their low two bits in the fifth
 *   cam_bayer_turn()  the colour pattern's order once the picture is mirrored or turned over
 *   cam_lapped()      whether the hardware came round to a slot of the ring before its reader was done with it
 *
 * The header in front of a frame is userland's too: sys/hakios.camera.h.
 */
#ifndef HAKIOS_CAMERA_FRAME_H
#define HAKIOS_CAMERA_FRAME_H

#include <stdbool.h>
#include <stdint.h>

/*
 * In the header's reserved[]: the number the sensor itself gives, for a reader that has a table by it (userland's
 * camera_sensor.h, CAMERA_MODEL). 0, as the core leaves it, where a back end does not say.
 */
#define CAM_HEADER_MODEL        0u

/* how a picture is changed on its way to the reader; both bits are half a turn */
#define CAM_TURN_MIRROR         1u              /* left and right swapped */
#define CAM_TURN_FLIP           2u              /* top and bottom swapped */
#define CAM_TURN_HALF           (CAM_TURN_MIRROR | CAM_TURN_FLIP)

#define CAM_RAW10_BYTES(w)      ((w) * 5 / 4)   /* a line of w pixels, w a multiple of four */

/* one line of w pixels from src (two bytes a pixel, the low one first) to dst (CAM_RAW10_BYTES(w)), mirrored if asked */
static inline void
cam_raw10_line(uint8_t *dst, const uint8_t *src, uint32_t w, bool mirror)
{
	for (uint32_t x = 0, o = 0; x < w; x += 4, o += 5) {
		uint32_t low = 0;

		for (uint32_t k = 0; k < 4; k++) {
			uint32_t p = mirror ? w - 1 - (x + k) : x + k;
			uint32_t v = ((uint32_t)src[2 * p] | ((uint32_t)src[2 * p + 1] << 8)) & 0x3ff;

			dst[o + k] = (uint8_t)(v >> 2);
			low |= (v & 3) << (2 * k);
		}
		dst[o + 4] = (uint8_t)low;
	}
}

/*
 * The order of a 2 x 2 cell (0 RGGB, 1 GRBG, 2 GBRG, 3 BGGR) after the turn. Each bit of the order is one of its
 * directions, for a picture an even number of pixels wide and high.
 */
static inline uint32_t
cam_bayer_turn(uint32_t bayer, uint32_t turn)
{
	return (bayer ^ turn) & 3;
}

/*
 * A ring of `slots' frames: the hardware starts on frame `mine's slot again when frame mine + slots - 1 has ended, and it
 * writes a frame faster than a reader packs one. Once it has finished the slot (frame mine + slots has ended, or the one
 * before it ended a whole frame's time ago), it passed the reader on the way down, and the lines below that point are the
 * newer frame's. since_newest: the time since the newest frame ended; frame_time: a frame's, a little short of it.
 */
static inline bool
cam_lapped(uint64_t mine, uint64_t newest, uint32_t slots, uint64_t since_newest, uint64_t frame_time)
{
	return newest >= mine + slots || (newest == mine + slots - 1 && since_newest > frame_time);
}

#endif /* HAKIOS_CAMERA_FRAME_H */
