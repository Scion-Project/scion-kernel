/* SPDX-License-Identifier: MIT-0 */
/*
 * A hardware key on its way to iOS, from any phone's key driver (hakios.exynos_keys.c, hakios.lga_keys.c). The iOS 27
 * tree has its own HID service in the kernel (sweet_hid_key); the iOS 16.5 tree has the queue of /dev/hakios-touch,
 * which a program in backboardd reads. button: HAKIOS_BUTTON_*, of sys/hakios.input.h. Not from interrupt context.
 */
#ifndef _HAKIOS_KEY_POST_H_
#define _HAKIOS_KEY_POST_H_

#include <stdbool.h>
#include <stdint.h>
#include <sys/hakios.input.h>
#if __has_include(<sys/hakios.sweet_hid.h>)
#include <sys/hakios.sweet_hid.h>
#define HAKIOS_KEY_POST_HID     1
#else
#define HAKIOS_KEY_POST_HID     0
#endif

static inline void
hakios_key_post(uint32_t button, bool down)
{
#if HAKIOS_KEY_POST_HID
	/* sweet_hid_key's order: 0 power, 1 volume up, 2 volume down, 3 home */
	switch (button) {
	case HAKIOS_BUTTON_LOCK:
		sweet_hid_key(0, down);
		break;
	case HAKIOS_BUTTON_VOLUME_UP:
		sweet_hid_key(1, down);
		break;
	case HAKIOS_BUTTON_VOLUME_DOWN:
		sweet_hid_key(2, down);
		break;
	case HAKIOS_BUTTON_HOME:
		sweet_hid_key(3, down);
		break;
	default:
		break;
	}
#else
	hakios_touch_post(down ? HAKIOS_BUTTON_DOWN : HAKIOS_BUTTON_UP, button, 0, 0);
#endif
}

#endif /* _HAKIOS_KEY_POST_H_ */
