/* SPDX-License-Identifier: MIT-0 */
/*
 * A finger on its way to iOS, from a touch driver that both kernel trees build (hakios.lga_touch.c). The iOS 27 tree has
 * its own HID service in the kernel, which takes panel pixels (sweet_hid_touch); the iOS 16.5 tree has the queue of
 * /dev/hakios-touch, which a program in backboardd reads and which takes 0 to 65535 (sys/hakios.input.h). Not from
 * interrupt context.
 */
#ifndef _HAKIOS_TOUCH_POST_H_
#define _HAKIOS_TOUCH_POST_H_

#include <stdint.h>
#include <sys/hakios.input.h>
#if __has_include(<sys/hakios.sweet_hid.h>)
#include <sys/hakios.sweet_hid.h>
#define HAKIOS_TOUCH_POST_HID   1
#else
#define HAKIOS_TOUCH_POST_HID   0
#endif

struct hakios_touch_place {
	uint16_t x, y;                          /* 0 to 65535, edge to edge */
	uint32_t pixel_x, pixel_y;              /* the same on the panel */
};

/* type: HAKIOS_TOUCH_DOWN, _MOVE or _UP */
static inline void
hakios_touch_post_finger(uint32_t type, uint32_t finger, const struct hakios_touch_place *at)
{
#if HAKIOS_TOUCH_POST_HID
	sweet_hid_touch((int)finger, type != HAKIOS_TOUCH_UP, (int)at->pixel_x, (int)at->pixel_y);
#else
	hakios_touch_post(type, finger, at->x, at->y);
#endif
}

#endif /* _HAKIOS_TOUCH_POST_H_ */
