/* SPDX-License-Identifier: MIT-0 */
/* tools/exynos_keys_wake_test.c: host test of drivers/input/hakios.exynos_keys_wake.h (tools/exynos-keys-wake-test.sh). */
#include <stdio.h>
#include "../drivers/input/hakios.exynos_keys_wake.h"

static int fails;
#define CHECK(c, m) do { if (!(c)) { fails++; fprintf(stderr, "FAIL %s\n", m); } } while (0)

int
main(void)
{
	/* the power key woke it and was let go before the driver looked: posted once */
	CHECK(keys_wake_post(KEYS_WAKE_POWER, KEYS_WAKE_POWER, true, true, false, false), "power: let go, posted");
	CHECK(keys_wake_post(KEYS_WAKE_BIXBY, KEYS_WAKE_BIXBY, true, true, false, false), "bixby: let go, posted");
	/* still held: the debounced path posts it */
	CHECK(!keys_wake_post(KEYS_WAKE_POWER, KEYS_WAKE_POWER, true, true, true, false), "power still held: not posted");
	CHECK(!keys_wake_post(KEYS_WAKE_POWER, KEYS_WAKE_POWER, true, true, false, true), "already reported: not twice");
	/* another key, or another reason */
	CHECK(!keys_wake_post(KEYS_WAKE_POWER, KEYS_WAKE_BIXBY, true, true, false, false), "power wake: bixby not posted");
	CHECK(!keys_wake_post(KEYS_WAKE_BIXBY, KEYS_WAKE_POWER, true, true, false, false), "bixby wake: power not posted");
	for (uint32_t r = 3; r < 16; r++) {
		CHECK(!keys_wake_post(r, KEYS_WAKE_POWER, true, true, false, false), "pmic/rtc/radio/timer/usb wakes post nothing");
		CHECK(!keys_wake_post(r, KEYS_WAKE_BIXBY, true, true, false, false), "pmic/rtc/radio/timer/usb wakes post nothing");
	}
	CHECK(!keys_wake_post(KEYS_WAKE_NONE, KEYS_WAKE_NONE, true, true, false, false), "no wake posts nothing");
	/* a pin that is not a key here, or a key held since boot */
	CHECK(!keys_wake_post(KEYS_WAKE_POWER, KEYS_WAKE_POWER, false, true, false, false), "unusable pin: nothing");
	CHECK(!keys_wake_post(KEYS_WAKE_POWER, KEYS_WAKE_POWER, true, false, false, false), "never seen released: nothing");
	/* the numbers match sweet_suspend's */
	CHECK(KEYS_WAKE_POWER == 1u && KEYS_WAKE_BIXBY == 2u, "wake numbers as enum sws_wake_reason");
	printf("exynos_keys_wake_test: %d failed\n", fails);
	return fails != 0;
}
