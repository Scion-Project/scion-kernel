/* SPDX-License-Identifier: MIT-0 */
/*
 * What the Pixel 10's temperature driver does when it is hot (hakios.lga_thermal_act.c): cores left idle, and the phone shut
 * down. The driver decides, this carries out. Both sleep: not for interrupt context.
 */
#ifndef HAKIOS_LGA_THERMAL_ACT_H
#define HAKIOS_LGA_THERMAL_ACT_H

#include <stdint.h>

/* leave alone the cores that hakios.lga_thermal_cores.h names for this level; the same as last time does nothing */
void lga_thermal_rest_cores(uint32_t level);

/* shut iOS down in good order and switch the phone off. Once: later calls wait for the
 * first, and after a minute switch off hard. */
void lga_thermal_shut_down(void);

/* switch the phone off now, nothing written, nobody asked; a restart if the firmware does not take that */
void lga_thermal_cut_off(void);

#endif /* HAKIOS_LGA_THERMAL_ACT_H */
