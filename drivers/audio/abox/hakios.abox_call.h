/* SPDX-License-Identifier: MIT-0 */
/*
 * hakios.abox_call.h: a call's audio, for the modem's driver (hakios.shannon_call.c). ABOX's driver has it
 * (hakios.exynos_abox.c); in a kernel without that driver no call is ever ready (hakios.stubs.c).
 */
#ifndef HAKIOS_ABOX_CALL_H
#define HAKIOS_ABOX_CALL_H

#include <stdbool.h>

bool hakios_abox_call_ready(void);      /* a call can have its voice now: until then none is made or answered */
void hakios_abox_call(int on);          /* 1: a call begins, 0: it is over */

#endif
