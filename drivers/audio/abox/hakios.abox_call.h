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
void hakios_abox_call_volume(int percent);      /* 0 to 100 */
void hakios_abox_call_tone(int key);            /* a key's tone heard on this phone too; 0: it stops */
int hakios_abox_call_mute(bool on);             /* the microphone; EINVAL with no call on */
int hakios_abox_call_speaker(bool on);          /* the loudspeaker or the earpiece; EINVAL with no call on */

/* ABOX's driver to the amplifiers' (hakios.max98512.c) */
enum hakios_call_amps { HAKIOS_CALL_NONE, HAKIOS_CALL_EARPIECE, HAKIOS_CALL_LOUD };
void hakios_max98512_call(enum hakios_call_amps how);

#endif
