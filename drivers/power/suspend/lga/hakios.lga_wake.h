/* SPDX-License-Identifier: MIT-0 */
/*
 * What wakes a sleeping Pixel 10, for hakios.s2idle.h: five pads of the CPM's pin controller, whose registers are always powered. The
 * device tree gives that controller "sswrp-wakeup-capable", so the same pads wake the phone from a deeper sleep too.
 *
 *   power, volume down, volume up   0x30, 0x33, 0x34, low while held (gpio-keys, each a wakeup-source)
 *   the modem                       0x19, CP2AP_WAKEUP, high while it wants the kernel. A sleep must not begin while it is
 *   Wi-Fi                           0x20, WLAN2AP_HOST_WAKE, taken as high: the stock kernel pulls the pad down
 * The clock is not a pad: the alarm in the main PMIC is reached through the CPM (docs/pixel10-sleep.md).
 *
 * Sources: the stock device tree's overlay for this phone (gpio-line-names, gpio-keys, the pads' settings), Google's factory image
 * CP4A.261205.008.B3. That the modem's line is a level, and high, is from Google's published modem driver (GPL-2.0), as a fact.
 */
#ifndef HAKIOS_LGA_WAKE_H
#define HAKIOS_LGA_WAKE_H

#include "hakios.lga_pad.h"
#include "hakios.s2idle.h"

#define LGA_WAKES 5u

static const struct s2idle_line lga_wake_line[LGA_WAKES] = {
	{ "the power key", false, false },
	{ "volume down", false, false },
	{ "volume up", false, false },
	{ "the modem", true, true },
	{ "Wi-Fi", true, false },
};

/* the pads, of the pin controller LGA_GPIO_CPM, in the same order */
static const uint8_t lga_wake_pad[LGA_WAKES] = { 0x30, 0x33, 0x34, 0x19, 0x20 };

/*
 * The lines' levels from their pads, a bit each. false: the controller does not answer. Then every register reads all ones, or all zeros;
 * the levels alone cannot tell, for Wi-Fi and the modem asking at once are five ones too
 */
static inline bool
lga_wake_levels(const struct lga_pad_state pad[LGA_WAKES], uint32_t *levels)
{
	bool some = false;

	*levels = 0;
	for (uint32_t i = 0; i < LGA_WAKES; i++) {
		if (pad[i].function == UINT32_MAX) {
			return false;
		}
		some = some || pad[i].function != 0 || pad[i].pull != 0 || pad[i].level;
		*levels |= (uint32_t)pad[i].level << i;
	}
	return some;
}

#endif /* HAKIOS_LGA_WAKE_H */
