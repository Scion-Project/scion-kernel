/* SPDX-License-Identifier: MIT-0 */
/*
 * sbmg.h: which MobileGestalt questions backboardd's b.dylib (sbmg.c) answers itself, and which slow ones it reports.
 * Plain C, header only, so that tools/sbmg_test.c can check it on the host.
 *
 * Why. With the light sensor's HID service on (shub_hid bit 0x10), CoreBrightness's auto-brightness module opens it
 * on backboardd's main thread, before the first display comes on: -[CBABModuleiOS addHIDServiceClient:] calls
 * AABC::open, which asks MobileGestalt for the glass colour in front of the sensor ("DeviceCoverGlassColor"; below 1:
 * "DeviceRGBColor"; else "DeviceBackingColor"). On the S9 that question is not in MobileGestalt's cache: it goes over
 * XPC to MobileGestaltHelper (com.apple.mobilegestalt.xpc) and waits. A boot spindump of backboardd (20 Dec 2026,
 * 24B156, shub_hid=0xf3) has 188 of the 223 samples of the main thread's last 2.2 s before "display on" in that one
 * question. Meanwhile chronod asks backboardd for the displays, gives up after 5 s and aborts.
 *
 * The answer is a colour code that tunes the sensor's lux for the glass's tint. Without one (MobileGestalt's default,
 * -1, which is also what CoreBrightness passes as the default) the module uses its untinted calibration. So for these
 * three keys only, with the switch on, b.dylib returns the caller's default (MGGetSInt32Answer) or no answer
 * (MGCopyAnswer) at once, as MobileGestalt itself does for a question it cannot answer.
 *
 * The switch, bb_mg=N on the boot line (a mask; default 0: nothing here does anything, every call is passed on):
 *   1  report to the console every MobileGestalt question backboardd asks that takes SBMG_SLOW_MS or more
 *      ("bb_mg: <key> took N ms (main thread)"); the key's name only, never its answer
 *   2  answer the glass colour keys at once, as above ("bb_mg: <key> answered at once")
 *
 * The keys are matched whole, by their plain names and by the obfuscated names MobileGestalt also takes
 * (base64 of md5("MGCopyAnswer" + name), the first 22 characters).
 */
#ifndef SBMG_H
#define SBMG_H

#include <stddef.h>
#include <string.h>

#define SBMG_LOG_SLOW           1u
#define SBMG_COLOUR_NOW         2u
#define SBMG_SLOW_MS            100u

static const char *const sbmg_colour_keys[] = {
	"DeviceCoverGlassColor", "9N7qIucqhr0Cy2/Tk27/hw",
	"DeviceRGBColor", "8/tysfSvORoyVg9IE901oQ",
	"DeviceBackingColor", "CJcvxERO5v/3IWjDFKZKRw",
	NULL
};

/* KEY is one of the glass colour keys, whole */
static inline int
sbmg_colour_key(const char *key)
{
	if (key == NULL) {
		return 0;
	}
	for (size_t i = 0; sbmg_colour_keys[i] != NULL; i++) {
		if (strcmp(key, sbmg_colour_keys[i]) == 0) {
			return 1;
		}
	}
	return 0;
}

/* answer KEY here, without asking MobileGestalt */
static inline int
sbmg_answer_now(unsigned mode, const char *key)
{
	return (mode & SBMG_COLOUR_NOW) != 0 && sbmg_colour_key(key);
}

/* report a question that took MS milliseconds */
static inline int
sbmg_report(unsigned mode, unsigned long long ms)
{
	return (mode & SBMG_LOG_SLOW) != 0 && ms >= SBMG_SLOW_MS;
}

#endif
