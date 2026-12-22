/* SPDX-License-Identifier: MIT-0 */
/*
 * Whether a charger is on the cable, as the battery driver last heard it (hakios.battery.c): 1, 0, or -1 not known (no
 * reading yet, or no battery driver: hakios.stubs.c). The power-off path asks it.
 */
#ifndef HAKIOS_BATTERY_CHARGER_H
#define HAKIOS_BATTERY_CHARGER_H

int hakios_battery_charger(void);

#endif
