/* SPDX-License-Identifier: MIT-0 */
/*
 * hakios.exynos_keys_wake.h: after a system sleep woken by a key (sweetsleep=, osfmk/arm64/sweet_suspend.c), whether the
 * keys driver (hakios.exynos_keys.c) must post that key's press itself. The sleep's wait loop sees the pin low within
 * 50 ms of the press; the driver's next look comes only after the resume, and a short press may be over by then. iOS
 * would get no button event and keep the screen dark, and the phone would go back to sleep. Plain C, no kernel
 * headers: tools/exynos-keys-wake-test.sh runs it on a host.
 */
#ifndef HAKIOS_EXYNOS_KEYS_WAKE_H
#define HAKIOS_EXYNOS_KEYS_WAKE_H

#include <stdbool.h>
#include <stdint.h>

/* The reasons sweet_suspend_take_wake() hands over (enum sws_wake_reason in hakios.sweet_suspend_hw.h). */
#define KEYS_WAKE_NONE          0u
#define KEYS_WAKE_POWER         1u      /* SWS_WAKE_POWER_KEY */
#define KEYS_WAKE_BIXBY         2u      /* SWS_WAKE_BIXBY_KEY */

/*
 * For the key `which` (KEYS_WAKE_POWER or KEYS_WAKE_BIXBY), given the wake reason taken this look: true = post a press
 * (down, then up) now. Only for the key that woke the phone, only if it is a usable key that was seen released before
 * (a key held since boot is never believed), and only if it is not held now and was not reported held: a key still
 * held is posted by the driver's own debounced path, and a press it already reported is not posted twice.
 */
static inline bool
keys_wake_post(uint32_t woke, uint32_t which, bool usable, bool live, bool held_now, bool reported_held)
{
	if (woke == KEYS_WAKE_NONE || woke != which) {
		return false;
	}
	return usable && live && !held_now && !reported_held;
}

#endif /* HAKIOS_EXYNOS_KEYS_WAKE_H */
