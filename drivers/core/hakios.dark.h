/* SPDX-License-Identifier: MIT-0 */
/*
 * The screen-off savings' one question: is the screen dark? The panel's driver answers it (hakios.s6e3ha8.c: from the
 * panel's sleep-in until its display-on after the wake); without one (hakios.stubs.c) the answer is always no, so no
 * saving is ever taken. Each saving asks this and has its own boot-arg to turn it off (docs/boot-args.md).
 * hakios_panel_asleep() is the panel's own state, the same span: what takes no flip and sends no TE.
 */
#ifndef HAKIOS_DARK_H
#define HAKIOS_DARK_H

#include <stdbool.h>

bool hakios_dark_saving(void);
bool hakios_panel_asleep(void);

/*
 * The panel is about to wake (hakios.s6e3ha8.c, before its sleep-out): the fingerprint reader (hakios.exynos_tee.c) is
 * prepared while the panel wakes, if the phone is locked. Without the driver (hakios.stubs.c) this asks for nothing.
 */
void hakios_exynos_finger_lit(void);

#endif
